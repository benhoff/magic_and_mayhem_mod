#pragma once

#include <QByteArray>
#include <QHostAddress>
#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>

#include <cstdint>
#include <map>
#include <memory>

namespace mnm::net {

inline constexpr std::uint16_t kDefaultRelayPort = 27962u;
inline constexpr std::size_t kMaxRelayPayloadBytes = 4096u;
inline constexpr std::size_t kMaxRelayRooms = 256u;
inline constexpr std::size_t kMaxRelayGuestsPerRoom = 16u;

QString normalizeRoomCode(const QString& raw);

// Lightweight NAT-traversal room-code TCP relay server.
// Hosts connect outbound to receive a short room code (e.g. "ABCD-1234"),
// and Guests behind strict CGNAT join by room code with zero port forwarding.
class QtNatRelayServer final : public QObject {
    Q_OBJECT

public:
    explicit QtNatRelayServer(QObject* parent = nullptr);
    ~QtNatRelayServer() override;

    bool startListening(const QHostAddress& address = QHostAddress::AnyIPv4,
                        std::uint16_t port = kDefaultRelayPort,
                        QString* error = nullptr);
    void stop();

    bool isListening() const { return server_ && server_->isListening(); }
    std::uint16_t listenPort() const { return server_ ? server_->serverPort() : 0u; }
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

private:
    struct Room {
        QString code;
        QTcpSocket* hostSocket = nullptr;
        std::uint16_t nextConnId = 1;
        std::map<std::uint16_t, QTcpSocket*> guests;
    };

    QString generateUniqueRoomCode() const;
    void handleFrame(QTcpSocket* sock, std::uint8_t cmd, std::uint16_t connId,
                     const QByteArray& payload);
    void sendRelayFrame(QTcpSocket* sock, std::uint8_t cmd, std::uint16_t connId,
                        const QByteArray& payload = {});

    std::unique_ptr<QTcpServer> server_;
    std::map<QString, Room> rooms_;
    std::map<QTcpSocket*, QString> hostSocketToRoom_;
    std::map<QTcpSocket*, std::pair<QString, std::uint16_t>> guestSocketToRoom_;
    std::map<QTcpSocket*, QByteArray> rxBuffers_;
};

// Host-side relay bridge: connects outbound to QtNatRelayServer, obtains a room code,
// and pipes each relayed Guest transparently into the local QtLockstepHostServer on loopback.
class QtRelayHostBridge final : public QObject {
    Q_OBJECT

public:
    explicit QtRelayHostBridge(QObject* parent = nullptr);
    ~QtRelayHostBridge() override;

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
    void errorOccurred(const QString& reason);
    void disconnected();

private Q_SLOTS:
    void onRelayConnected();
    void onRelayReadyRead();
    void onRelayDisconnected();

private:
    void handleFrame(std::uint8_t cmd, std::uint16_t connId, const QByteArray& payload);
    void sendRelayFrame(std::uint8_t cmd, std::uint16_t connId, const QByteArray& payload = {});

    std::uint16_t localLockstepPort_ = 0;
    QString preferredCode_;
    QString roomCode_;
    std::unique_ptr<QTcpSocket> relaySocket_;
    QByteArray rxBuffer_;
    std::map<std::uint16_t, QTcpSocket*> localSockets_;
    std::map<std::uint16_t, QByteArray> pendingToLocal_;
};

// Guest-side relay bridge: joins a room code on QtNatRelayServer and exposes a local
// loopback TCP port that QtLockstepPeerClient connects to transparently in TCP mode.
class QtRelayGuestBridge final : public QObject {
    Q_OBJECT

public:
    explicit QtRelayGuestBridge(QObject* parent = nullptr);
    ~QtRelayGuestBridge() override;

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
    void errorOccurred(const QString& reason);
    void disconnected();

private Q_SLOTS:
    void onRelayConnected();
    void onRelayReadyRead();
    void onRelayDisconnected();
    void onLocalClientConnected();

private:
    void handleFrame(std::uint8_t cmd, std::uint16_t connId, const QByteArray& payload);
    void sendRelayFrame(std::uint8_t cmd, std::uint16_t connId, const QByteArray& payload = {});

    QString roomCode_;
    std::uint16_t connId_ = 0;
    bool joined_ = false;
    std::unique_ptr<QTcpServer> localServer_;
    QTcpSocket* localClient_ = nullptr;
    std::unique_ptr<QTcpSocket> relaySocket_;
    QByteArray rxBuffer_;
    QByteArray pendingToLocal_;
};

} // namespace mnm::net
