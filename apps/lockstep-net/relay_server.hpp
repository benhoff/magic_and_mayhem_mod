#pragma once

#include "tls_config.hpp"

#include <QByteArray>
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
#include <utility>

namespace mnm::net {

inline constexpr std::uint16_t kDefaultRelayPort = 27962u;
inline constexpr std::size_t kMaxRelayPayloadBytes = 4096u;
inline constexpr std::size_t kMaxRelayRooms = 256u;
inline constexpr std::size_t kMaxRelayGuestsPerRoom = 16u;

QString normalizeRoomCode(const QString& raw);

// Lightweight NAT-traversal room-code TCP + UDP relay server with optional TLS 1.2+.
// Hosts connect outbound to receive a short room code (e.g. "ABCD-1234"),
// and Guests behind strict CGNAT join by room code with zero port forwarding.
// TCP carries reliable control/lobby/handshake (optionally TLS-encrypted);
// token-authenticated UDP on the same port relays battle LockstepFrame turns with zero
// TCP head-of-line blocking (silently falling back to TCP if UDP is blocked).
class QtNatRelayServer final : public QObject {
    Q_OBJECT

public:
    explicit QtNatRelayServer(QObject* parent = nullptr);
    ~QtNatRelayServer() override;

    void setTlsConfig(const TlsServerConfig& cfg) { tlsConfig_ = cfg; }
    bool isTlsEnabled() const { return server_ && server_->isTlsEnabled(); }
    void setUdpRelayEnabled(bool enabled) { udpRelayEnabled_ = enabled; }
    bool isUdpRelayEnabled() const { return udpRelayEnabled_; }

    bool startListening(const QHostAddress& address = QHostAddress::AnyIPv4,
                        std::uint16_t port = kDefaultRelayPort,
                        QString* error = nullptr);
    void stop();

    bool isListening() const { return server_ && server_->isListening(); }
    std::uint16_t listenPort() const { return server_ ? server_->serverPort() : 0u; }
    bool isUdpRelayListening() const {
        return udpSocket_ && udpSocket_->state() == QAbstractSocket::BoundState;
    }
    std::uint16_t udpRelayPort() const { return udpSocket_ ? udpSocket_->localPort() : 0u; }
    std::uint64_t udpPacketsRelayed() const { return udpPacketsRelayed_; }
    std::size_t activeRoomCount() const { return rooms_.size(); }

Q_SIGNALS:
    void roomCreated(const QString& roomCode);
    void roomClosed(const QString& roomCode);
    void guestJoinedRoom(const QString& roomCode, quint16 connId);
    void logMessage(const QString& line);

private Q_SLOTS:
    void onNewConnection();
    void onSocketReadyRead();
    void onSocketDisconnected();
    void onUdpReadyRead();

private:
    struct UdpEndpoint {
        QHostAddress address;
        std::uint16_t port = 0;
    };

    struct Room {
        QString code;
        QTcpSocket* hostSocket = nullptr;
        std::uint64_t hostUdpToken = 0;
        std::optional<UdpEndpoint> hostUdpEndpoint;
        std::uint16_t nextConnId = 1;
        std::map<std::uint16_t, QTcpSocket*> guests;
        std::map<std::uint16_t, std::uint64_t> guestUdpTokens;
        std::map<std::uint16_t, UdpEndpoint> guestUdpEndpoints;
    };

    QString generateUniqueRoomCode() const;
    std::uint64_t generateUniqueUdpToken() const;
    void handleFrame(QTcpSocket* sock, std::uint8_t cmd, std::uint16_t connId,
                     const QByteArray& payload);
    void sendRelayFrame(QTcpSocket* sock, std::uint8_t cmd, std::uint16_t connId,
                        const QByteArray& payload = {});

    TlsServerConfig tlsConfig_;
    bool udpRelayEnabled_ = true;
    std::unique_ptr<TlsTcpServer> server_;
    std::unique_ptr<QUdpSocket> udpSocket_;
    std::uint64_t udpPacketsRelayed_ = 0;
    std::map<QString, Room> rooms_;
    std::map<QTcpSocket*, QString> hostSocketToRoom_;
    std::map<QTcpSocket*, std::pair<QString, std::uint16_t>> guestSocketToRoom_;
    std::map<std::uint64_t, QString> hostTokenToRoom_;
    std::map<std::uint64_t, std::pair<QString, std::uint16_t>> guestTokenToRoom_;
    std::map<QTcpSocket*, QByteArray> rxBuffers_;
};

// Host-side relay bridge: connects outbound to QtNatRelayServer (plain TCP or TLS),
// obtains a room code, and pipes each relayed Guest's TCP + UDP traffic transparently
// into the local QtLockstepHostServer on loopback.
class QtRelayHostBridge final : public QObject {
    Q_OBJECT

public:
    explicit QtRelayHostBridge(QObject* parent = nullptr);
    ~QtRelayHostBridge() override;

    void setTlsConfig(const TlsClientConfig& cfg) { tlsConfig_ = cfg; }
    bool isTlsEncrypted() const { return isSocketEncrypted(relaySocket_.get()); }
    bool isUdpFastPathReady() const { return relayUdpReady_; }

    bool start(const QHostAddress& relayAddress,
               std::uint16_t relayPort,
               std::uint16_t localLockstepPort,
               const QString& preferredCode = {});
    void stop();

    bool isConnected() const {
        return relaySocket_ && relaySocket_->state() == QAbstractSocket::ConnectedState;
    }
    const QString& roomCode() const { return roomCode_; }

Q_SIGNALS:
    void roomCreated(const QString& roomCode);
    void udpFastPathReady();
    void errorOccurred(const QString& reason);
    void disconnected();

private Q_SLOTS:
    void onRelayTransportReady();
    void onRelayReadyRead();
    void onRelayDisconnected();
    void onRelayUdpReadyRead();
    void onUdpKeepaliveTick();

private:
    void handleFrame(std::uint8_t cmd, std::uint16_t connId, const QByteArray& payload);
    void sendRelayFrame(std::uint8_t cmd, std::uint16_t connId, const QByteArray& payload = {});
    void sendUdpRegister();

    TlsClientConfig tlsConfig_;
    QHostAddress relayAddress_;
    std::uint16_t localLockstepPort_ = 0;
    std::uint16_t relayUdpPort_ = 0;
    std::uint64_t hostUdpToken_ = 0;
    bool relayUdpReady_ = false;
    QString preferredCode_;
    QString roomCode_;
    std::unique_ptr<QTcpSocket> relaySocket_;
    std::unique_ptr<QUdpSocket> relayUdpSocket_;
    QTimer udpKeepaliveTimer_;
    QByteArray rxBuffer_;
    std::map<std::uint16_t, QTcpSocket*> localSockets_;
    std::map<std::uint16_t, QUdpSocket*> localUdpSockets_;
    std::map<std::uint16_t, QByteArray> pendingToLocal_;
};

// Guest-side relay bridge: joins a room code on QtNatRelayServer (plain TCP or TLS)
// and exposes a local loopback TCP + UDP port that QtLockstepPeerClient connects to
// transparently in Hybrid (automatic UDP fast-path with TCP fallback) or TCP mode.
class QtRelayGuestBridge final : public QObject {
    Q_OBJECT

public:
    explicit QtRelayGuestBridge(QObject* parent = nullptr);
    ~QtRelayGuestBridge() override;

    void setTlsConfig(const TlsClientConfig& cfg) { tlsConfig_ = cfg; }
    bool isTlsEncrypted() const { return isSocketEncrypted(relaySocket_.get()); }
    bool isUdpFastPathReady() const { return relayUdpReady_; }

    bool start(const QHostAddress& relayAddress,
               std::uint16_t relayPort,
               const QString& roomCode);
    void stop();

    std::uint16_t localBridgePort() const {
        return localServer_ ? localServer_->serverPort() : 0u;
    }
    bool isJoined() const { return joined_; }

Q_SIGNALS:
    void readyToConnectLocally(quint16 localPort);
    void udpFastPathReady();
    void errorOccurred(const QString& reason);
    void disconnected();

private Q_SLOTS:
    void onRelayTransportReady();
    void onRelayReadyRead();
    void onRelayDisconnected();
    void onLocalClientConnected();
    void onLocalUdpReadyRead();
    void onRelayUdpReadyRead();
    void onUdpKeepaliveTick();

private:
    void handleFrame(std::uint8_t cmd, std::uint16_t connId, const QByteArray& payload);
    void sendRelayFrame(std::uint8_t cmd, std::uint16_t connId, const QByteArray& payload = {});
    void sendUdpRegister();

    TlsClientConfig tlsConfig_;
    QHostAddress relayAddress_;
    QString roomCode_;
    std::uint16_t connId_ = 0;
    std::uint16_t relayUdpPort_ = 0;
    std::uint64_t guestUdpToken_ = 0;
    std::uint16_t localClientUdpPort_ = 0;
    bool joined_ = false;
    bool relayUdpReady_ = false;
    std::unique_ptr<QTcpServer> localServer_;
    std::unique_ptr<QUdpSocket> localUdpSocket_;
    QTcpSocket* localClient_ = nullptr;
    std::unique_ptr<QTcpSocket> relaySocket_;
    std::unique_ptr<QUdpSocket> relayUdpSocket_;
    QTimer udpKeepaliveTimer_;
    QByteArray rxBuffer_;
    QByteArray pendingToLocal_;
};

} // namespace mnm::net
