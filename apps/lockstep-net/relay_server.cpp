#include "relay_server.hpp"

#include <QPointer>
#include <QRandomGenerator>

#include <algorithm>

namespace mnm::net {

namespace {

enum RelayCmd : std::uint8_t {
    kCmdHostCreate = 0x01,
    kCmdHostCreated = 0x02,
    kCmdGuestJoin = 0x03,
    kCmdGuestJoined = 0x04,
    kCmdJoinOk = 0x05,
    kCmdData = 0x06,
    kCmdClose = 0x07,
    kCmdError = 0x08,
    kCmdPing = 0x09,
    kCmdPong = 0x0a,
};

constexpr std::size_t kRelayHeaderBytes = 5u;
constexpr std::size_t kMaxRelayRxBufferBytes = 65536u;

QByteArray encodeRelayFrame(std::uint8_t cmd, std::uint16_t connId, const QByteArray& payload) {
    QByteArray out;
    out.reserve(static_cast<qsizetype>(kRelayHeaderBytes) + payload.size());
    out.append(static_cast<char>(cmd));
    out.append(static_cast<char>((connId >> 8u) & 0xffu));
    out.append(static_cast<char>(connId & 0xffu));
    const auto len = static_cast<std::uint16_t>(payload.size());
    out.append(static_cast<char>((len >> 8u) & 0xffu));
    out.append(static_cast<char>(len & 0xffu));
    out.append(payload);
    return out;
}

enum class PopResult : std::uint8_t { NeedMore, Ok, Error };

PopResult tryPopRelayFrame(QByteArray& buf,
                           std::uint8_t& outCmd,
                           std::uint16_t& outConnId,
                           QByteArray& outPayload) {
    if (buf.size() < static_cast<qsizetype>(kRelayHeaderBytes)) {
        return PopResult::NeedMore;
    }
    const auto* p = reinterpret_cast<const std::uint8_t*>(buf.constData());
    const std::uint8_t cmd = p[0];
    const std::uint16_t connId = (static_cast<std::uint16_t>(p[1]) << 8u) | p[2];
    const std::uint16_t len = (static_cast<std::uint16_t>(p[3]) << 8u) | p[4];
    if (len > kMaxRelayPayloadBytes) {
        buf.clear();
        return PopResult::Error;
    }
    if (buf.size() < static_cast<qsizetype>(kRelayHeaderBytes + len)) {
        return PopResult::NeedMore;
    }
    outCmd = cmd;
    outConnId = connId;
    outPayload = buf.mid(static_cast<qsizetype>(kRelayHeaderBytes), len);
    buf.remove(0, static_cast<qsizetype>(kRelayHeaderBytes + len));
    return PopResult::Ok;
}

} // namespace

QString normalizeRoomCode(const QString& raw) {
    QString clean;
    clean.reserve(9);
    for (QChar ch : raw.trimmed().toUpper()) {
        if (ch.isLetterOrNumber()) {
            clean.append(ch);
        }
    }
    if (clean.size() == 8) {
        return clean.left(4) + QLatin1Char('-') + clean.mid(4);
    }
    return clean;
}

// ---------------------------------------------------------------------------
// QtNatRelayServer
// ---------------------------------------------------------------------------

QtNatRelayServer::QtNatRelayServer(QObject* parent) : QObject(parent) {}

QtNatRelayServer::~QtNatRelayServer() {
    stop();
}

bool QtNatRelayServer::startListening(const QHostAddress& address,
                                      std::uint16_t port,
                                      QString* error) {
    stop();
    server_ = std::make_unique<QTcpServer>(this);
    connect(server_.get(), &QTcpServer::newConnection, this, &QtNatRelayServer::onNewConnection);
    if (!server_->listen(address, port)) {
        if (error) {
            *error = server_->errorString();
        }
        server_.reset();
        return false;
    }
    Q_EMIT logMessage(QStringLiteral("NAT relay listening on %1:%2")
                          .arg(server_->serverAddress().toString())
                          .arg(server_->serverPort()));
    return true;
}

void QtNatRelayServer::stop() {
    for (auto& [sock, _] : rxBuffers_) {
        if (sock) {
            sock->disconnect(this);
            sock->close();
            sock->deleteLater();
        }
    }
    rxBuffers_.clear();
    rooms_.clear();
    hostSocketToRoom_.clear();
    guestSocketToRoom_.clear();
    if (server_) {
        server_->close();
        server_.reset();
    }
}

QString QtNatRelayServer::generateUniqueRoomCode() const {
    static constexpr const char kAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    for (int attempt = 0; attempt < 64; ++attempt) {
        QString code;
        code.reserve(9);
        for (int i = 0; i < 8; ++i) {
            if (i == 4) {
                code.append(QLatin1Char('-'));
            }
            const quint32 r = QRandomGenerator::system()->bounded(32u);
            code.append(QLatin1Char(kAlphabet[r]));
        }
        if (rooms_.find(code) == rooms_.end()) {
            return code;
        }
    }
    return {};
}

void QtNatRelayServer::sendRelayFrame(QTcpSocket* sock,
                                      std::uint8_t cmd,
                                      std::uint16_t connId,
                                      const QByteArray& payload) {
    if (!sock || sock->state() != QAbstractSocket::ConnectedState) {
        return;
    }
    const QByteArray frame = encodeRelayFrame(cmd, connId, payload);
    (void)sock->write(frame);
    sock->flush();
}

void QtNatRelayServer::onNewConnection() {
    while (server_ && server_->hasPendingConnections()) {
        QTcpSocket* sock = server_->nextPendingConnection();
        if (!sock) {
            continue;
        }
        sock->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        sock->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
        rxBuffers_.emplace(sock, QByteArray{});
        connect(sock, &QTcpSocket::readyRead, this, &QtNatRelayServer::onSocketReadyRead);
        connect(sock, &QTcpSocket::disconnected, this, &QtNatRelayServer::onSocketDisconnected);
    }
}

void QtNatRelayServer::onSocketReadyRead() {
    QPointer<QTcpSocket> sock = qobject_cast<QTcpSocket*>(sender());
    if (!sock) {
        return;
    }
    while (sock && sock->bytesAvailable() > 0) {
        auto it = rxBuffers_.find(sock.data());
        if (it == rxBuffers_.end()) {
            return;
        }
        const std::size_t curSize = static_cast<std::size_t>(it->second.size());
        if (curSize >= kMaxRelayRxBufferBytes) {
            sock->disconnectFromHost();
            return;
        }
        const QByteArray chunk = sock->read(static_cast<qint64>(kMaxRelayRxBufferBytes - curSize));
        if (chunk.isEmpty()) {
            break;
        }
        it->second.append(chunk);
        for (;;) {
            if (!sock) {
                return;
            }
            auto cur = rxBuffers_.find(sock.data());
            if (cur == rxBuffers_.end()) {
                return;
            }
            std::uint8_t cmd = 0;
            std::uint16_t connId = 0;
            QByteArray payload;
            const PopResult pr = tryPopRelayFrame(cur->second, cmd, connId, payload);
            if (pr == PopResult::NeedMore) {
                break;
            }
            if (pr == PopResult::Error) {
                sock->disconnectFromHost();
                return;
            }
            handleFrame(sock.data(), cmd, connId, payload);
        }
    }
}

void QtNatRelayServer::handleFrame(QTcpSocket* sock,
                                   std::uint8_t cmd,
                                   std::uint16_t connId,
                                   const QByteArray& payload) {
    if (cmd == kCmdPing) {
        sendRelayFrame(sock, kCmdPong, connId);
        return;
    }
    if (cmd == kCmdHostCreate) {
        if (hostSocketToRoom_.count(sock) || guestSocketToRoom_.count(sock)) {
            return;
        }
        if (rooms_.size() >= kMaxRelayRooms) {
            sendRelayFrame(sock, kCmdError, 0, QByteArrayLiteral("Relay server is at capacity"));
            sock->disconnectFromHost();
            return;
        }
        QString code = normalizeRoomCode(QString::fromUtf8(payload));
        if (code.size() != 9 || rooms_.count(code)) {
            code = generateUniqueRoomCode();
        }
        if (code.isEmpty()) {
            sendRelayFrame(sock, kCmdError, 0, QByteArrayLiteral("Failed to allocate room code"));
            sock->disconnectFromHost();
            return;
        }
        Room room;
        room.code = code;
        room.hostSocket = sock;
        rooms_.emplace(code, std::move(room));
        hostSocketToRoom_[sock] = code;
        sendRelayFrame(sock, kCmdHostCreated, 0, code.toUtf8());
        Q_EMIT roomCreated(code);
        Q_EMIT logMessage(QStringLiteral("Room %1 created").arg(code));
        return;
    }
    if (cmd == kCmdGuestJoin) {
        if (hostSocketToRoom_.count(sock) || guestSocketToRoom_.count(sock)) {
            return;
        }
        const QString code = normalizeRoomCode(QString::fromUtf8(payload));
        auto it = rooms_.find(code);
        if (it == rooms_.end() || !it->second.hostSocket) {
            sendRelayFrame(sock, kCmdError, 0, QByteArrayLiteral("Room code not found"));
            sock->disconnectFromHost();
            return;
        }
        if (it->second.guests.size() >= kMaxRelayGuestsPerRoom) {
            sendRelayFrame(sock, kCmdError, 0, QByteArrayLiteral("Relay room is full"));
            sock->disconnectFromHost();
            return;
        }
        const std::uint16_t id = it->second.nextConnId++;
        it->second.guests[id] = sock;
        guestSocketToRoom_[sock] = {code, id};
        sendRelayFrame(it->second.hostSocket, kCmdGuestJoined, id);
        sendRelayFrame(sock, kCmdJoinOk, id, code.toUtf8());
        Q_EMIT guestJoinedRoom(code, id);
        return;
    }
    if (cmd == kCmdData) {
        if (const auto hit = hostSocketToRoom_.find(sock); hit != hostSocketToRoom_.end()) {
            auto rit = rooms_.find(hit->second);
            if (rit != rooms_.end()) {
                if (const auto git = rit->second.guests.find(connId);
                    git != rit->second.guests.end() && git->second) {
                    sendRelayFrame(git->second, kCmdData, connId, payload);
                }
            }
            return;
        }
        if (const auto git = guestSocketToRoom_.find(sock); git != guestSocketToRoom_.end()) {
            auto rit = rooms_.find(git->second.first);
            if (rit != rooms_.end() && rit->second.hostSocket) {
                sendRelayFrame(rit->second.hostSocket, kCmdData, git->second.second, payload);
            }
            return;
        }
    }
    if (cmd == kCmdClose) {
        if (const auto hit = hostSocketToRoom_.find(sock); hit != hostSocketToRoom_.end()) {
            auto rit = rooms_.find(hit->second);
            if (rit != rooms_.end()) {
                if (const auto git = rit->second.guests.find(connId);
                    git != rit->second.guests.end()) {
                    QTcpSocket* gsock = git->second;
                    rit->second.guests.erase(git);
                    if (gsock) {
                        guestSocketToRoom_.erase(gsock);
                        gsock->disconnectFromHost();
                    }
                }
            }
        }
    }
}

void QtNatRelayServer::onSocketDisconnected() {
    auto* sock = qobject_cast<QTcpSocket*>(sender());
    if (!sock) {
        return;
    }
    if (const auto hit = hostSocketToRoom_.find(sock); hit != hostSocketToRoom_.end()) {
        const QString code = hit->second;
        hostSocketToRoom_.erase(hit);
        if (const auto rit = rooms_.find(code); rit != rooms_.end()) {
            for (auto& [cid, gsock] : rit->second.guests) {
                if (gsock) {
                    guestSocketToRoom_.erase(gsock);
                    sendRelayFrame(gsock, kCmdClose, cid);
                    gsock->disconnectFromHost();
                }
            }
            rooms_.erase(rit);
        }
        Q_EMIT roomClosed(code);
        Q_EMIT logMessage(QStringLiteral("Room %1 closed").arg(code));
    } else if (const auto git = guestSocketToRoom_.find(sock); git != guestSocketToRoom_.end()) {
        const QString code = git->second.first;
        const std::uint16_t cid = git->second.second;
        guestSocketToRoom_.erase(git);
        if (const auto rit = rooms_.find(code); rit != rooms_.end()) {
            rit->second.guests.erase(cid);
            if (rit->second.hostSocket) {
                sendRelayFrame(rit->second.hostSocket, kCmdClose, cid);
            }
        }
    }
    rxBuffers_.erase(sock);
    sock->deleteLater();
}

// ---------------------------------------------------------------------------
// QtRelayHostBridge
// ---------------------------------------------------------------------------

QtRelayHostBridge::QtRelayHostBridge(QObject* parent) : QObject(parent) {}

QtRelayHostBridge::~QtRelayHostBridge() {
    stop();
}

bool QtRelayHostBridge::start(const QHostAddress& relayAddress,
                              std::uint16_t relayPort,
                              std::uint16_t localLockstepPort,
                              const QString& preferredCode) {
    stop();
    localLockstepPort_ = localLockstepPort;
    preferredCode_ = preferredCode;
    relaySocket_ = std::make_unique<QTcpSocket>(this);
    relaySocket_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    connect(relaySocket_.get(), &QTcpSocket::connected, this,
            &QtRelayHostBridge::onRelayConnected);
    connect(relaySocket_.get(), &QTcpSocket::readyRead, this,
            &QtRelayHostBridge::onRelayReadyRead);
    connect(relaySocket_.get(), &QTcpSocket::disconnected, this,
            &QtRelayHostBridge::onRelayDisconnected);
    connect(relaySocket_.get(), &QTcpSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError err) {
                if (err != QAbstractSocket::RemoteHostClosedError && relaySocket_) {
                    Q_EMIT errorOccurred(relaySocket_->errorString());
                }
            });
    relaySocket_->connectToHost(relayAddress, relayPort);
    return true;
}

void QtRelayHostBridge::stop() {
    roomCode_.clear();
    rxBuffer_.clear();
    pendingToLocal_.clear();
    for (auto& [_, sock] : localSockets_) {
        if (sock) {
            sock->disconnect(this);
            sock->close();
            sock->deleteLater();
        }
    }
    localSockets_.clear();
    if (relaySocket_) {
        relaySocket_->disconnect(this);
        relaySocket_->close();
        relaySocket_.reset();
    }
}

void QtRelayHostBridge::sendRelayFrame(std::uint8_t cmd,
                                       std::uint16_t connId,
                                       const QByteArray& payload) {
    if (!relaySocket_ || relaySocket_->state() != QAbstractSocket::ConnectedState) {
        return;
    }
    (void)relaySocket_->write(encodeRelayFrame(cmd, connId, payload));
    relaySocket_->flush();
}

void QtRelayHostBridge::onRelayConnected() {
    sendRelayFrame(kCmdHostCreate, 0, preferredCode_.toUtf8());
}

void QtRelayHostBridge::onRelayReadyRead() {
    while (relaySocket_ && relaySocket_->bytesAvailable() > 0) {
        const std::size_t curSize = static_cast<std::size_t>(rxBuffer_.size());
        if (curSize >= kMaxRelayRxBufferBytes) {
            relaySocket_->disconnectFromHost();
            return;
        }
        const QByteArray chunk =
            relaySocket_->read(static_cast<qint64>(kMaxRelayRxBufferBytes - curSize));
        if (chunk.isEmpty()) {
            break;
        }
        rxBuffer_.append(chunk);
        for (;;) {
            if (!relaySocket_) {
                return;
            }
            std::uint8_t cmd = 0;
            std::uint16_t connId = 0;
            QByteArray payload;
            const PopResult pr = tryPopRelayFrame(rxBuffer_, cmd, connId, payload);
            if (pr == PopResult::NeedMore) {
                break;
            }
            if (pr == PopResult::Error) {
                relaySocket_->disconnectFromHost();
                return;
            }
            handleFrame(cmd, connId, payload);
        }
    }
}

void QtRelayHostBridge::handleFrame(std::uint8_t cmd,
                                    std::uint16_t connId,
                                    const QByteArray& payload) {
    if (cmd == kCmdHostCreated) {
        roomCode_ = QString::fromUtf8(payload);
        Q_EMIT roomCreated(roomCode_);
        return;
    }
    if (cmd == kCmdError) {
        Q_EMIT errorOccurred(QString::fromUtf8(payload));
        return;
    }
    if (cmd == kCmdGuestJoined) {
        auto* local = new QTcpSocket(this);
        local->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        localSockets_[connId] = local;
        connect(local, &QTcpSocket::connected, this, [this, connId, local]() {
            if (const auto pit = pendingToLocal_.find(connId); pit != pendingToLocal_.end()) {
                (void)local->write(pit->second);
                local->flush();
                pendingToLocal_.erase(pit);
            }
        });
        connect(local, &QTcpSocket::readyRead, this, [this, connId, local]() {
            while (local->bytesAvailable() > 0) {
                const QByteArray chunk = local->read(static_cast<qint64>(kMaxRelayPayloadBytes));
                if (chunk.isEmpty()) {
                    break;
                }
                sendRelayFrame(kCmdData, connId, chunk);
            }
        });
        connect(local, &QTcpSocket::disconnected, this, [this, connId, local]() {
            localSockets_.erase(connId);
            pendingToLocal_.erase(connId);
            sendRelayFrame(kCmdClose, connId);
            local->deleteLater();
        });
        local->connectToHost(QHostAddress::LocalHost, localLockstepPort_);
        return;
    }
    if (cmd == kCmdData) {
        const auto it = localSockets_.find(connId);
        if (it == localSockets_.end() || !it->second) {
            return;
        }
        if (it->second->state() == QAbstractSocket::ConnectedState) {
            (void)it->second->write(payload);
            it->second->flush();
        } else {
            pendingToLocal_[connId].append(payload);
        }
        return;
    }
    if (cmd == kCmdClose) {
        pendingToLocal_.erase(connId);
        if (const auto it = localSockets_.find(connId); it != localSockets_.end()) {
            QTcpSocket* s = it->second;
            localSockets_.erase(it);
            if (s) {
                s->disconnect(this);
                s->close();
                s->deleteLater();
            }
        }
    }
}

void QtRelayHostBridge::onRelayDisconnected() {
    for (auto& [_, sock] : localSockets_) {
        if (sock) {
            sock->disconnect(this);
            sock->close();
            sock->deleteLater();
        }
    }
    localSockets_.clear();
    pendingToLocal_.clear();
    Q_EMIT disconnected();
}

// ---------------------------------------------------------------------------
// QtRelayGuestBridge
// ---------------------------------------------------------------------------

QtRelayGuestBridge::QtRelayGuestBridge(QObject* parent) : QObject(parent) {}

QtRelayGuestBridge::~QtRelayGuestBridge() {
    stop();
}

bool QtRelayGuestBridge::start(const QHostAddress& relayAddress,
                               std::uint16_t relayPort,
                               const QString& roomCode) {
    stop();
    roomCode_ = normalizeRoomCode(roomCode);
    if (roomCode_.isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("Room code cannot be empty"));
        return false;
    }
    localServer_ = std::make_unique<QTcpServer>(this);
    connect(localServer_.get(), &QTcpServer::newConnection, this,
            &QtRelayGuestBridge::onLocalClientConnected);
    if (!localServer_->listen(QHostAddress::LocalHost, 0)) {
        Q_EMIT errorOccurred(localServer_->errorString());
        localServer_.reset();
        return false;
    }
    relaySocket_ = std::make_unique<QTcpSocket>(this);
    relaySocket_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    connect(relaySocket_.get(), &QTcpSocket::connected, this,
            &QtRelayGuestBridge::onRelayConnected);
    connect(relaySocket_.get(), &QTcpSocket::readyRead, this,
            &QtRelayGuestBridge::onRelayReadyRead);
    connect(relaySocket_.get(), &QTcpSocket::disconnected, this,
            &QtRelayGuestBridge::onRelayDisconnected);
    connect(relaySocket_.get(), &QTcpSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError err) {
                if (err != QAbstractSocket::RemoteHostClosedError && relaySocket_) {
                    Q_EMIT errorOccurred(relaySocket_->errorString());
                }
            });
    relaySocket_->connectToHost(relayAddress, relayPort);
    return true;
}

void QtRelayGuestBridge::stop() {
    joined_ = false;
    connId_ = 0;
    rxBuffer_.clear();
    pendingToLocal_.clear();
    if (localClient_) {
        localClient_->disconnect(this);
        localClient_->close();
        localClient_->deleteLater();
        localClient_ = nullptr;
    }
    if (localServer_) {
        localServer_->close();
        localServer_.reset();
    }
    if (relaySocket_) {
        relaySocket_->disconnect(this);
        relaySocket_->close();
        relaySocket_.reset();
    }
}

void QtRelayGuestBridge::sendRelayFrame(std::uint8_t cmd,
                                        std::uint16_t connId,
                                        const QByteArray& payload) {
    if (!relaySocket_ || relaySocket_->state() != QAbstractSocket::ConnectedState) {
        return;
    }
    (void)relaySocket_->write(encodeRelayFrame(cmd, connId, payload));
    relaySocket_->flush();
}

void QtRelayGuestBridge::onRelayConnected() {
    sendRelayFrame(kCmdGuestJoin, 0, roomCode_.toUtf8());
}

void QtRelayGuestBridge::onRelayReadyRead() {
    while (relaySocket_ && relaySocket_->bytesAvailable() > 0) {
        const std::size_t curSize = static_cast<std::size_t>(rxBuffer_.size());
        if (curSize >= kMaxRelayRxBufferBytes) {
            relaySocket_->disconnectFromHost();
            return;
        }
        const QByteArray chunk =
            relaySocket_->read(static_cast<qint64>(kMaxRelayRxBufferBytes - curSize));
        if (chunk.isEmpty()) {
            break;
        }
        rxBuffer_.append(chunk);
        for (;;) {
            if (!relaySocket_) {
                return;
            }
            std::uint8_t cmd = 0;
            std::uint16_t connId = 0;
            QByteArray payload;
            const PopResult pr = tryPopRelayFrame(rxBuffer_, cmd, connId, payload);
            if (pr == PopResult::NeedMore) {
                break;
            }
            if (pr == PopResult::Error) {
                relaySocket_->disconnectFromHost();
                return;
            }
            handleFrame(cmd, connId, payload);
        }
    }
}

void QtRelayGuestBridge::handleFrame(std::uint8_t cmd,
                                     std::uint16_t connId,
                                     const QByteArray& payload) {
    if (cmd == kCmdJoinOk) {
        connId_ = connId;
        joined_ = true;
        Q_EMIT readyToConnectLocally(localBridgePort());
        return;
    }
    if (cmd == kCmdError) {
        Q_EMIT errorOccurred(QString::fromUtf8(payload));
        return;
    }
    if (cmd == kCmdData) {
        if (localClient_ && localClient_->state() == QAbstractSocket::ConnectedState) {
            (void)localClient_->write(payload);
            localClient_->flush();
        } else {
            pendingToLocal_.append(payload);
        }
        return;
    }
    if (cmd == kCmdClose) {
        if (localClient_) {
            localClient_->disconnectFromHost();
        }
    }
}

void QtRelayGuestBridge::onLocalClientConnected() {
    while (localServer_ && localServer_->hasPendingConnections()) {
        QTcpSocket* sock = localServer_->nextPendingConnection();
        if (!sock) {
            continue;
        }
        if (localClient_) {
            sock->disconnectFromHost();
            sock->deleteLater();
            continue;
        }
        localClient_ = sock;
        localClient_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        connect(localClient_, &QTcpSocket::readyRead, this, [this]() {
            while (localClient_ && localClient_->bytesAvailable() > 0) {
                const QByteArray chunk =
                    localClient_->read(static_cast<qint64>(kMaxRelayPayloadBytes));
                if (chunk.isEmpty()) {
                    break;
                }
                sendRelayFrame(kCmdData, connId_, chunk);
            }
        });
        connect(localClient_, &QTcpSocket::disconnected, this, [this]() {
            if (localClient_) {
                localClient_->deleteLater();
                localClient_ = nullptr;
            }
            if (relaySocket_) {
                relaySocket_->disconnectFromHost();
            }
        });
        if (!pendingToLocal_.isEmpty()) {
            (void)localClient_->write(pendingToLocal_);
            localClient_->flush();
            pendingToLocal_.clear();
        }
    }
}

void QtRelayGuestBridge::onRelayDisconnected() {
    joined_ = false;
    if (localClient_) {
        localClient_->disconnectFromHost();
    }
    Q_EMIT disconnected();
}

} // namespace mnm::net
