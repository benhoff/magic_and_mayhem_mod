#include "relay_server.hpp"

#include <QNetworkDatagram>
#include <QPointer>
#include <QRandomGenerator>

#ifndef QT_NO_SSL
#include <QSslSocket>
#endif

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
    kCmdUdpToken = 0x0b,
};

enum RelayUdpType : std::uint8_t {
    kUdpTypeRegister = 0x01,
    kUdpTypeData = 0x02,
    kUdpTypeAck = 0x03,
};

enum RelayUdpRole : std::uint8_t {
    kUdpRoleHost = 0x00,
    kUdpRoleGuest = 0x01,
};

constexpr std::size_t kRelayHeaderBytes = 5u;
constexpr std::size_t kRelayUdpHeaderBytes = 14u; // 'M','R',type,role,connId(2),token(8)
constexpr std::size_t kMaxRelayRxBufferBytes = 65536u;

void appendBe16(QByteArray& out, std::uint16_t v) {
    out.append(static_cast<char>((v >> 8u) & 0xffu));
    out.append(static_cast<char>(v & 0xffu));
}

void appendBe64(QByteArray& out, std::uint64_t v) {
    for (int shift = 56; shift >= 0; shift -= 8) {
        out.append(static_cast<char>((v >> static_cast<unsigned>(shift)) & 0xffu));
    }
}

std::uint16_t readBe16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8u) | p[1]);
}

std::uint64_t readBe64(const std::uint8_t* p) {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v = (v << 8u) | p[i];
    }
    return v;
}

QByteArray encodeRelayFrame(std::uint8_t cmd, std::uint16_t connId, const QByteArray& payload) {
    QByteArray out;
    out.reserve(static_cast<qsizetype>(kRelayHeaderBytes) + payload.size());
    out.append(static_cast<char>(cmd));
    appendBe16(out, connId);
    appendBe16(out, static_cast<std::uint16_t>(payload.size()));
    out.append(payload);
    return out;
}

QByteArray encodeRelayUdpPacket(std::uint8_t type,
                                std::uint8_t role,
                                std::uint16_t connId,
                                std::uint64_t token,
                                const QByteArray& payload = {}) {
    QByteArray out;
    out.reserve(static_cast<qsizetype>(kRelayUdpHeaderBytes) + payload.size());
    out.append('M');
    out.append('R');
    out.append(static_cast<char>(type));
    out.append(static_cast<char>(role));
    appendBe16(out, connId);
    appendBe64(out, token);
    out.append(payload);
    return out;
}

bool decodeRelayUdpPacket(const QByteArray& raw,
                          std::uint8_t& outType,
                          std::uint8_t& outRole,
                          std::uint16_t& outConnId,
                          std::uint64_t& outToken,
                          QByteArray& outPayload) {
    if (raw.size() < static_cast<qsizetype>(kRelayUdpHeaderBytes) ||
        static_cast<std::size_t>(raw.size()) > kRelayUdpHeaderBytes + kMaxRelayPayloadBytes) {
        return false;
    }
    const auto* p = reinterpret_cast<const std::uint8_t*>(raw.constData());
    if (p[0] != 'M' || p[1] != 'R') {
        return false;
    }
    outType = p[2];
    outRole = p[3];
    outConnId = readBe16(p + 4);
    outToken = readBe64(p + 6);
    outPayload = raw.mid(static_cast<qsizetype>(kRelayUdpHeaderBytes));
    return outToken != 0u;
}

QByteArray encodeUdpTokenPayload(std::uint16_t udpPort, std::uint64_t token) {
    QByteArray payload;
    payload.reserve(10);
    appendBe16(payload, udpPort);
    appendBe64(payload, token);
    return payload;
}

bool decodeUdpTokenPayload(const QByteArray& payload,
                           std::uint16_t& outUdpPort,
                           std::uint64_t& outToken) {
    if (payload.size() != 10) {
        return false;
    }
    const auto* p = reinterpret_cast<const std::uint8_t*>(payload.constData());
    outUdpPort = readBe16(p);
    outToken = readBe64(p + 2);
    return outUdpPort != 0u && outToken != 0u;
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
    const std::uint16_t connId = readBe16(p + 1);
    const std::uint16_t len = readBe16(p + 3);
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

QHostAddress normalizeIpv4(const QHostAddress& addr) {
    bool ok = false;
    const quint32 v4 = addr.toIPv4Address(&ok);
    return ok ? QHostAddress(v4) : addr;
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
    server_ = std::make_unique<TlsTcpServer>(this);
    if (tlsConfig_.enabled) {
        QString tlsErr;
        if (!server_->configureTls(tlsConfig_, &tlsErr)) {
            if (error) {
                *error = tlsErr;
            }
            server_.reset();
            return false;
        }
    }
    connect(server_.get(), &TlsTcpServer::tlsErrorOccurred, this,
            [this](const QString& reason) {
                Q_EMIT logMessage(QStringLiteral("TLS handshake error: %1").arg(reason));
            });
    connect(server_.get(), &QTcpServer::newConnection, this, &QtNatRelayServer::onNewConnection);
    if (!server_->listen(address, port)) {
        if (error) {
            *error = server_->errorString();
        }
        server_.reset();
        return false;
    }

    if (udpRelayEnabled_) {
        udpSocket_ = std::make_unique<QUdpSocket>(this);
        connect(udpSocket_.get(), &QUdpSocket::readyRead, this,
                &QtNatRelayServer::onUdpReadyRead);
        if (!udpSocket_->bind(address, server_->serverPort())) {
            Q_EMIT logMessage(
                QStringLiteral("UDP relay fast-path unavailable on port %1 (%2) — TCP-only mode")
                    .arg(server_->serverPort())
                    .arg(udpSocket_->errorString()));
            udpSocket_.reset();
        }
    }

    Q_EMIT logMessage(QStringLiteral("NAT relay listening on %1:%2 (TLS=%3, UDP fast-path=%4)")
                          .arg(server_->serverAddress().toString())
                          .arg(server_->serverPort())
                          .arg(isTlsEnabled() ? QStringLiteral("on") : QStringLiteral("off"),
                               isUdpRelayListening() ? QStringLiteral("on") : QStringLiteral("off")));
    return true;
}

void QtNatRelayServer::stop() {
    if (udpSocket_) {
        udpSocket_->disconnect(this);
        udpSocket_->close();
        udpSocket_.reset();
    }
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
    hostTokenToRoom_.clear();
    guestTokenToRoom_.clear();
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

std::uint64_t QtNatRelayServer::generateUniqueUdpToken() const {
    for (int attempt = 0; attempt < 64; ++attempt) {
        const std::uint64_t tok = QRandomGenerator::system()->generate64();
        if (tok != 0u && hostTokenToRoom_.count(tok) == 0u &&
            guestTokenToRoom_.count(tok) == 0u) {
            return tok;
        }
    }
    return 0u;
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
        if (isUdpRelayListening()) {
            room.hostUdpToken = generateUniqueUdpToken();
            if (room.hostUdpToken != 0u) {
                hostTokenToRoom_[room.hostUdpToken] = code;
            }
        }
        const std::uint64_t hostTok = room.hostUdpToken;
        rooms_.emplace(code, std::move(room));
        hostSocketToRoom_[sock] = code;
        sendRelayFrame(sock, kCmdHostCreated, 0, code.toUtf8());
        if (isUdpRelayListening() && hostTok != 0u) {
            sendRelayFrame(sock, kCmdUdpToken, 0,
                           encodeUdpTokenPayload(udpRelayPort(), hostTok));
        }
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
        std::uint64_t guestTok = 0u;
        if (isUdpRelayListening()) {
            guestTok = generateUniqueUdpToken();
            if (guestTok != 0u) {
                it->second.guestUdpTokens[id] = guestTok;
                guestTokenToRoom_[guestTok] = {code, id};
            }
        }
        sendRelayFrame(it->second.hostSocket, kCmdGuestJoined, id);
        sendRelayFrame(sock, kCmdJoinOk, id, code.toUtf8());
        if (isUdpRelayListening() && guestTok != 0u) {
            sendRelayFrame(sock, kCmdUdpToken, id,
                           encodeUdpTokenPayload(udpRelayPort(), guestTok));
        }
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
                if (const auto tokIt = rit->second.guestUdpTokens.find(connId);
                    tokIt != rit->second.guestUdpTokens.end()) {
                    guestTokenToRoom_.erase(tokIt->second);
                    rit->second.guestUdpTokens.erase(tokIt);
                }
                rit->second.guestUdpEndpoints.erase(connId);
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

void QtNatRelayServer::onUdpReadyRead() {
    while (udpSocket_ && udpSocket_->hasPendingDatagrams()) {
        const QNetworkDatagram dg = udpSocket_->receiveDatagram();
        if (!dg.isValid()) {
            continue;
        }
        std::uint8_t type = 0;
        std::uint8_t role = 0;
        std::uint16_t connId = 0;
        std::uint64_t token = 0;
        QByteArray payload;
        if (!decodeRelayUdpPacket(dg.data(), type, role, connId, token, payload)) {
            continue;
        }
        const UdpEndpoint sender{normalizeIpv4(dg.senderAddress()),
                                 static_cast<std::uint16_t>(dg.senderPort())};

        if (role == kUdpRoleHost) {
            const auto tit = hostTokenToRoom_.find(token);
            if (tit == hostTokenToRoom_.end()) {
                continue;
            }
            auto rit = rooms_.find(tit->second);
            if (rit == rooms_.end() || rit->second.hostUdpToken != token) {
                continue;
            }
            rit->second.hostUdpEndpoint = sender;
            if (type == kUdpTypeRegister) {
                const QByteArray ack =
                    encodeRelayUdpPacket(kUdpTypeAck, kUdpRoleHost, 0, token);
                (void)udpSocket_->writeDatagram(ack, sender.address, sender.port);
            } else if (type == kUdpTypeData && !payload.isEmpty()) {
                const auto epIt = rit->second.guestUdpEndpoints.find(connId);
                const auto gTokIt = rit->second.guestUdpTokens.find(connId);
                if (epIt != rit->second.guestUdpEndpoints.end() &&
                    gTokIt != rit->second.guestUdpTokens.end()) {
                    const QByteArray fwd = encodeRelayUdpPacket(
                        kUdpTypeData, kUdpRoleHost, connId, gTokIt->second, payload);
                    (void)udpSocket_->writeDatagram(fwd, epIt->second.address, epIt->second.port);
                    ++udpPacketsRelayed_;
                }
            }
            continue;
        }

        if (role == kUdpRoleGuest) {
            const auto tit = guestTokenToRoom_.find(token);
            if (tit == guestTokenToRoom_.end() || tit->second.second != connId) {
                continue;
            }
            auto rit = rooms_.find(tit->second.first);
            if (rit == rooms_.end()) {
                continue;
            }
            const auto gTokIt = rit->second.guestUdpTokens.find(connId);
            if (gTokIt == rit->second.guestUdpTokens.end() || gTokIt->second != token) {
                continue;
            }
            rit->second.guestUdpEndpoints[connId] = sender;
            if (type == kUdpTypeRegister) {
                const QByteArray ack =
                    encodeRelayUdpPacket(kUdpTypeAck, kUdpRoleGuest, connId, token);
                (void)udpSocket_->writeDatagram(ack, sender.address, sender.port);
            } else if (type == kUdpTypeData && !payload.isEmpty() &&
                       rit->second.hostUdpEndpoint.has_value() &&
                       rit->second.hostUdpToken != 0u) {
                const QByteArray fwd = encodeRelayUdpPacket(
                    kUdpTypeData, kUdpRoleGuest, connId, rit->second.hostUdpToken, payload);
                (void)udpSocket_->writeDatagram(fwd, rit->second.hostUdpEndpoint->address,
                                                rit->second.hostUdpEndpoint->port);
                ++udpPacketsRelayed_;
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
            if (rit->second.hostUdpToken != 0u) {
                hostTokenToRoom_.erase(rit->second.hostUdpToken);
            }
            for (const auto& [_, gTok] : rit->second.guestUdpTokens) {
                guestTokenToRoom_.erase(gTok);
            }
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
            if (const auto tokIt = rit->second.guestUdpTokens.find(cid);
                tokIt != rit->second.guestUdpTokens.end()) {
                guestTokenToRoom_.erase(tokIt->second);
                rit->second.guestUdpTokens.erase(tokIt);
            }
            rit->second.guestUdpEndpoints.erase(cid);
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

QtRelayHostBridge::QtRelayHostBridge(QObject* parent) : QObject(parent) {
    connect(&udpKeepaliveTimer_, &QTimer::timeout, this,
            &QtRelayHostBridge::onUdpKeepaliveTick);
}

QtRelayHostBridge::~QtRelayHostBridge() {
    stop();
}

bool QtRelayHostBridge::start(const QHostAddress& relayAddress,
                              std::uint16_t relayPort,
                              std::uint16_t localLockstepPort,
                              const QString& preferredCode) {
    stop();
    relayAddress_ = relayAddress;
    localLockstepPort_ = localLockstepPort;
    preferredCode_ = preferredCode;

    QString tlsErr;
    relaySocket_ = createClientTcpSocket(tlsConfig_, this, &tlsErr);
    if (!relaySocket_) {
        Q_EMIT errorOccurred(tlsErr);
        return false;
    }
    relaySocket_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
#ifndef QT_NO_SSL
    if (tlsConfig_.enabled) {
        if (auto* sslSock = qobject_cast<QSslSocket*>(relaySocket_.get())) {
            connect(sslSock, &QSslSocket::encrypted, this,
                    &QtRelayHostBridge::onRelayTransportReady);
            connect(sslSock, &QSslSocket::sslErrors, this,
                    [this](const QList<QSslError>& errs) {
                        if (!tlsConfig_.allowSelfSigned && !errs.isEmpty()) {
                            Q_EMIT errorOccurred(errs.front().errorString());
                        }
                    });
        }
    } else
#endif
    {
        connect(relaySocket_.get(), &QTcpSocket::connected, this,
                &QtRelayHostBridge::onRelayTransportReady);
    }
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
    connectClientTcpSocket(relaySocket_.get(), tlsConfig_, relayAddress, relayPort);
    return true;
}

void QtRelayHostBridge::stop() {
    udpKeepaliveTimer_.stop();
    relayUdpPort_ = 0;
    hostUdpToken_ = 0;
    relayUdpReady_ = false;
    roomCode_.clear();
    rxBuffer_.clear();
    pendingToLocal_.clear();
    if (relayUdpSocket_) {
        relayUdpSocket_->disconnect(this);
        relayUdpSocket_->close();
        relayUdpSocket_.reset();
    }
    for (auto& [_, usock] : localUdpSockets_) {
        if (usock) {
            usock->disconnect(this);
            usock->close();
            usock->deleteLater();
        }
    }
    localUdpSockets_.clear();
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

void QtRelayHostBridge::sendUdpRegister() {
    if (!relayUdpSocket_ || relayUdpPort_ == 0u || hostUdpToken_ == 0u) {
        return;
    }
    const QByteArray reg =
        encodeRelayUdpPacket(kUdpTypeRegister, kUdpRoleHost, 0, hostUdpToken_);
    (void)relayUdpSocket_->writeDatagram(reg, relayAddress_, relayUdpPort_);
}

void QtRelayHostBridge::onUdpKeepaliveTick() {
    sendUdpRegister();
    if (relayUdpReady_ && udpKeepaliveTimer_.interval() < 5000) {
        udpKeepaliveTimer_.setInterval(5000);
    }
}

void QtRelayHostBridge::onRelayTransportReady() {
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

void QtRelayHostBridge::onRelayUdpReadyRead() {
    while (relayUdpSocket_ && relayUdpSocket_->hasPendingDatagrams()) {
        const QNetworkDatagram dg = relayUdpSocket_->receiveDatagram();
        if (!dg.isValid()) {
            continue;
        }
        std::uint8_t type = 0;
        std::uint8_t role = 0;
        std::uint16_t connId = 0;
        std::uint64_t token = 0;
        QByteArray payload;
        if (!decodeRelayUdpPacket(dg.data(), type, role, connId, token, payload) ||
            token != hostUdpToken_) {
            continue;
        }
        if (type == kUdpTypeAck && role == kUdpRoleHost) {
            const bool wasReady = relayUdpReady_;
            relayUdpReady_ = true;
            udpKeepaliveTimer_.setInterval(5000);
            if (!wasReady) {
                Q_EMIT udpFastPathReady();
            }
            continue;
        }
        if (type == kUdpTypeData && role == kUdpRoleGuest && !payload.isEmpty()) {
            const auto uit = localUdpSockets_.find(connId);
            if (uit != localUdpSockets_.end() && uit->second) {
                (void)uit->second->writeDatagram(payload, QHostAddress::LocalHost,
                                                 localLockstepPort_);
            }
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
    if (cmd == kCmdUdpToken) {
        std::uint16_t uPort = 0;
        std::uint64_t tok = 0;
        if (decodeUdpTokenPayload(payload, uPort, tok)) {
            relayUdpPort_ = uPort;
            hostUdpToken_ = tok;
            relayUdpReady_ = false;
            relayUdpSocket_ = std::make_unique<QUdpSocket>(this);
            connect(relayUdpSocket_.get(), &QUdpSocket::readyRead, this,
                    &QtRelayHostBridge::onRelayUdpReadyRead);
            if (relayUdpSocket_->bind(QHostAddress::AnyIPv4, 0)) {
                sendUdpRegister();
                udpKeepaliveTimer_.start(250);
            } else {
                relayUdpSocket_.reset();
            }
        }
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

        // Dedicated per-guest loopback UDP socket so QtLockstepHostServer maps each
        // relayed guest to its own unique loopback UDP endpoint.
        auto* localUdp = new QUdpSocket(this);
        if (localUdp->bind(QHostAddress::LocalHost, 0)) {
            localUdpSockets_[connId] = localUdp;
            connect(localUdp, &QUdpSocket::readyRead, this, [this, connId, localUdp]() {
                while (localUdp->hasPendingDatagrams()) {
                    const QNetworkDatagram dg = localUdp->receiveDatagram();
                    if (!dg.isValid() || dg.data().isEmpty() || !relayUdpSocket_ ||
                        relayUdpPort_ == 0u || hostUdpToken_ == 0u) {
                        continue;
                    }
                    const QByteArray wrapped = encodeRelayUdpPacket(
                        kUdpTypeData, kUdpRoleHost, connId, hostUdpToken_, dg.data());
                    (void)relayUdpSocket_->writeDatagram(wrapped, relayAddress_, relayUdpPort_);
                }
            });
        } else {
            localUdp->deleteLater();
        }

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
            if (const auto uit = localUdpSockets_.find(connId); uit != localUdpSockets_.end()) {
                if (uit->second) {
                    uit->second->disconnect(this);
                    uit->second->close();
                    uit->second->deleteLater();
                }
                localUdpSockets_.erase(uit);
            }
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
        if (const auto uit = localUdpSockets_.find(connId); uit != localUdpSockets_.end()) {
            if (uit->second) {
                uit->second->disconnect(this);
                uit->second->close();
                uit->second->deleteLater();
            }
            localUdpSockets_.erase(uit);
        }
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
    udpKeepaliveTimer_.stop();
    relayUdpReady_ = false;
    for (auto& [_, usock] : localUdpSockets_) {
        if (usock) {
            usock->disconnect(this);
            usock->close();
            usock->deleteLater();
        }
    }
    localUdpSockets_.clear();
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

QtRelayGuestBridge::QtRelayGuestBridge(QObject* parent) : QObject(parent) {
    connect(&udpKeepaliveTimer_, &QTimer::timeout, this,
            &QtRelayGuestBridge::onUdpKeepaliveTick);
}

QtRelayGuestBridge::~QtRelayGuestBridge() {
    stop();
}

bool QtRelayGuestBridge::start(const QHostAddress& relayAddress,
                               std::uint16_t relayPort,
                               const QString& roomCode) {
    stop();
    relayAddress_ = relayAddress;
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

    // Bind local UDP bridge socket on the exact same loopback port as localServer_ so a
    // Hybrid QtLockstepPeerClient automatically discovers and uses UDP fast-path over relay.
    localUdpSocket_ = std::make_unique<QUdpSocket>(this);
    connect(localUdpSocket_.get(), &QUdpSocket::readyRead, this,
            &QtRelayGuestBridge::onLocalUdpReadyRead);
    if (!localUdpSocket_->bind(QHostAddress::LocalHost, localServer_->serverPort())) {
        localUdpSocket_.reset();
    }

    QString tlsErr;
    relaySocket_ = createClientTcpSocket(tlsConfig_, this, &tlsErr);
    if (!relaySocket_) {
        Q_EMIT errorOccurred(tlsErr);
        stop();
        return false;
    }
    relaySocket_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
#ifndef QT_NO_SSL
    if (tlsConfig_.enabled) {
        if (auto* sslSock = qobject_cast<QSslSocket*>(relaySocket_.get())) {
            connect(sslSock, &QSslSocket::encrypted, this,
                    &QtRelayGuestBridge::onRelayTransportReady);
            connect(sslSock, &QSslSocket::sslErrors, this,
                    [this](const QList<QSslError>& errs) {
                        if (!tlsConfig_.allowSelfSigned && !errs.isEmpty()) {
                            Q_EMIT errorOccurred(errs.front().errorString());
                        }
                    });
        }
    } else
#endif
    {
        connect(relaySocket_.get(), &QTcpSocket::connected, this,
                &QtRelayGuestBridge::onRelayTransportReady);
    }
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
    connectClientTcpSocket(relaySocket_.get(), tlsConfig_, relayAddress, relayPort);
    return true;
}

void QtRelayGuestBridge::stop() {
    udpKeepaliveTimer_.stop();
    joined_ = false;
    relayUdpReady_ = false;
    connId_ = 0;
    relayUdpPort_ = 0;
    guestUdpToken_ = 0;
    localClientUdpPort_ = 0;
    rxBuffer_.clear();
    pendingToLocal_.clear();
    if (relayUdpSocket_) {
        relayUdpSocket_->disconnect(this);
        relayUdpSocket_->close();
        relayUdpSocket_.reset();
    }
    if (localUdpSocket_) {
        localUdpSocket_->disconnect(this);
        localUdpSocket_->close();
        localUdpSocket_.reset();
    }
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

void QtRelayGuestBridge::sendUdpRegister() {
    if (!relayUdpSocket_ || relayUdpPort_ == 0u || guestUdpToken_ == 0u || connId_ == 0u) {
        return;
    }
    const QByteArray reg =
        encodeRelayUdpPacket(kUdpTypeRegister, kUdpRoleGuest, connId_, guestUdpToken_);
    (void)relayUdpSocket_->writeDatagram(reg, relayAddress_, relayUdpPort_);
}

void QtRelayGuestBridge::onUdpKeepaliveTick() {
    sendUdpRegister();
    if (relayUdpReady_ && udpKeepaliveTimer_.interval() < 5000) {
        udpKeepaliveTimer_.setInterval(5000);
    }
}

void QtRelayGuestBridge::onRelayTransportReady() {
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

void QtRelayGuestBridge::onLocalUdpReadyRead() {
    while (localUdpSocket_ && localUdpSocket_->hasPendingDatagrams()) {
        const QNetworkDatagram dg = localUdpSocket_->receiveDatagram();
        if (!dg.isValid() || dg.data().isEmpty()) {
            continue;
        }
        localClientUdpPort_ = static_cast<std::uint16_t>(dg.senderPort());
        if (!relayUdpSocket_ || relayUdpPort_ == 0u || guestUdpToken_ == 0u || connId_ == 0u) {
            continue;
        }
        const QByteArray wrapped = encodeRelayUdpPacket(
            kUdpTypeData, kUdpRoleGuest, connId_, guestUdpToken_, dg.data());
        (void)relayUdpSocket_->writeDatagram(wrapped, relayAddress_, relayUdpPort_);
    }
}

void QtRelayGuestBridge::onRelayUdpReadyRead() {
    while (relayUdpSocket_ && relayUdpSocket_->hasPendingDatagrams()) {
        const QNetworkDatagram dg = relayUdpSocket_->receiveDatagram();
        if (!dg.isValid()) {
            continue;
        }
        std::uint8_t type = 0;
        std::uint8_t role = 0;
        std::uint16_t connId = 0;
        std::uint64_t token = 0;
        QByteArray payload;
        if (!decodeRelayUdpPacket(dg.data(), type, role, connId, token, payload) ||
            token != guestUdpToken_ || connId != connId_) {
            continue;
        }
        if (type == kUdpTypeAck && role == kUdpRoleGuest) {
            const bool wasReady = relayUdpReady_;
            relayUdpReady_ = true;
            udpKeepaliveTimer_.setInterval(5000);
            if (!wasReady) {
                Q_EMIT udpFastPathReady();
            }
            continue;
        }
        if (type == kUdpTypeData && role == kUdpRoleHost && !payload.isEmpty() &&
            localUdpSocket_ && localClientUdpPort_ != 0u) {
            (void)localUdpSocket_->writeDatagram(payload, QHostAddress::LocalHost,
                                                 localClientUdpPort_);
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
    if (cmd == kCmdUdpToken) {
        std::uint16_t uPort = 0;
        std::uint64_t tok = 0;
        if (decodeUdpTokenPayload(payload, uPort, tok)) {
            relayUdpPort_ = uPort;
            guestUdpToken_ = tok;
            relayUdpReady_ = false;
            relayUdpSocket_ = std::make_unique<QUdpSocket>(this);
            connect(relayUdpSocket_.get(), &QUdpSocket::readyRead, this,
                    &QtRelayGuestBridge::onRelayUdpReadyRead);
            if (relayUdpSocket_->bind(QHostAddress::AnyIPv4, 0)) {
                sendUdpRegister();
                udpKeepaliveTimer_.start(250);
            } else {
                relayUdpSocket_.reset();
            }
        }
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
    udpKeepaliveTimer_.stop();
    joined_ = false;
    relayUdpReady_ = false;
    if (localClient_) {
        localClient_->disconnectFromHost();
    }
    Q_EMIT disconnected();
}

} // namespace mnm::net
