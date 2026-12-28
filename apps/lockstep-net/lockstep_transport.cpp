#include "lockstep_transport.hpp"

#include <QNetworkDatagram>
#include <QPointer>
#include <QRandomGenerator>
#ifndef QT_NO_SSL
#include <QSslSocket>
#endif

#include <algorithm>
#include <cstring>
#include <iomanip>
#include <sstream>

namespace mnm::net {

namespace {

using namespace mnm::game;

void writeBigEndianU16(QByteArray& dst, std::uint16_t value) {
    dst.append(static_cast<char>((value >> 8u) & 0xffu));
    dst.append(static_cast<char>(value & 0xffu));
}

std::uint16_t readBigEndianU16(const char* ptr) {
    const auto hi = static_cast<std::uint16_t>(static_cast<std::uint8_t>(ptr[0]));
    const auto lo = static_cast<std::uint16_t>(static_cast<std::uint8_t>(ptr[1]));
    return static_cast<std::uint16_t>((hi << 8u) | lo);
}

std::uint64_t fnv1a64Bytes(const char* data, std::size_t size) {
    std::uint64_t h = 14695981039346656037ULL;
    for (std::size_t i = 0; i < size; ++i) {
        h ^= static_cast<std::uint8_t>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

} // namespace

// ---------------------------------------------------------------------------
// TCP Stream Framing Helpers
// ---------------------------------------------------------------------------

bool appendTcpFramedLockstepPacket(const Pe32LockstepPacket& packet,
                                   QByteArray& outStream,
                                   std::string* error) {
    std::vector<std::uint8_t> encoded;
    if (!encodeLockstepPacket(packet, encoded, error)) {
        return false;
    }
    if (encoded.size() > kPe32LockstepFrameBufferBytes) {
        if (error) {
            *error = "encoded lockstep packet exceeds 1024-byte TCP frame cap";
        }
        return false;
    }
    writeBigEndianU16(outStream, static_cast<std::uint16_t>(encoded.size()));
    outStream.append(reinterpret_cast<const char*>(encoded.data()),
                     static_cast<qsizetype>(encoded.size()));
    return true;
}

TcpPopStatus tryPopTcpFramedLockstepPacket(QByteArray& rxBuffer,
                                           Pe32LockstepPacket& outPacket,
                                           std::string* error) {
    if (rxBuffer.size() < 2) {
        return TcpPopStatus::NeedMoreBytes;
    }
    const std::uint16_t frameLen = readBigEndianU16(rxBuffer.constData());
    if (frameLen == 0u || frameLen > kPe32LockstepFrameBufferBytes) {
        if (error) {
            *error = "invalid TCP lockstep frame length (must be 1..1024 bytes)";
        }
        rxBuffer.clear();
        return TcpPopStatus::ProtocolError;
    }
    if (rxBuffer.size() < static_cast<qsizetype>(2u + frameLen)) {
        return TcpPopStatus::NeedMoreBytes;
    }
    const auto* payloadPtr = reinterpret_cast<const std::uint8_t*>(rxBuffer.constData() + 2);
    const bool ok = decodeLockstepPacket(payloadPtr, frameLen, outPacket, error);
    rxBuffer.remove(0, static_cast<qsizetype>(2u + frameLen));
    return ok ? TcpPopStatus::Decoded : TcpPopStatus::ProtocolError;
}

std::int32_t recommendedLockstepDelayFramesForRttMs(std::uint32_t maxRttMs) {
    // Cover ~1 RTT + jitter buffer in 50 ms (20 Hz) ticks, clamped to [2, 10].
    const std::int32_t frames = static_cast<std::int32_t>((maxRttMs + 49u) / 50u) + 2;
    return std::clamp<std::int32_t>(frames, 2, kPe32MaxMessageDelayFrames);
}

// ---------------------------------------------------------------------------
// QtLockstepHostServer
// ---------------------------------------------------------------------------

QtLockstepHostServer::QtLockstepHostServer(LockstepNetMode mode, QObject* parent)
    : QObject(parent), mode_(mode) {
    serverClock_.start();
    connect(&inactivityTimer_, &QTimer::timeout, this,
            &QtLockstepHostServer::onInactivityWatchdogTick);
}

QtLockstepHostServer::~QtLockstepHostServer() {
    stop();
}

bool QtLockstepHostServer::expectPeerSlot(std::uint8_t peerSlot, std::string name) {
    return host_.registerPeer(peerSlot, std::move(name));
}

void QtLockstepHostServer::setDynamicSlotRange(std::uint8_t minSlot, std::uint8_t maxSlot) {
    if (minSlot >= 1u && minSlot <= maxSlot && maxSlot <= kPe32LockstepMaxPeers) {
        dynamicMinSlot_ = minSlot;
        dynamicMaxSlot_ = maxSlot;
    } else {
        dynamicMinSlot_ = 0;
        dynamicMaxSlot_ = 0;
    }
}

QString canonicalIpKey(const QHostAddress& addr) {
    if (addr.isNull()) {
        return {};
    }
    bool ok = false;
    const quint32 v4 = addr.toIPv4Address(&ok);
    if (ok) {
        return QHostAddress(v4).toString();
    }
    return addr.toString().toLower();
}

void QtLockstepHostServer::setPeerTeam(std::uint8_t peerSlot, std::int8_t team) {
    if (peerSlot < 1u || peerSlot > kPe32LockstepMaxPeers) {
        return;
    }
    if (team < 0) {
        peerTeams_.erase(peerSlot);
    } else {
        peerTeams_[peerSlot] = team;
    }
}

void QtLockstepHostServer::clearPeerTeams() {
    peerTeams_.clear();
}

bool QtLockstepHostServer::kickPeer(std::uint8_t peerSlot, std::string_view reason) {
    if (peerSlot < 1u || peerSlot > kPe32LockstepMaxPeers) {
        return false;
    }
    const bool hadPeer = host_.isPeerConnected(peerSlot) ||
                         tcpPeers_.find(peerSlot) != tcpPeers_.end() ||
                         udpPeers_.find(peerSlot) != udpPeers_.end();
    if (!hadPeer) {
        return false;
    }
    std::string json = "{\"k\":\"reject\",\"r\":\"";
    for (char ch : reason) {
        if (ch == '"' || ch == '\\') {
            json.push_back('\\');
        }
        if (static_cast<unsigned char>(ch) >= 0x20u) {
            json.push_back(ch);
        }
    }
    json += "\"}";
    (void)sendSessionControlToPeer(peerSlot, json);
    synthesizePeerDisconnect(peerSlot, /*timedOut=*/false);
    return true;
}

bool QtLockstepHostServer::kickSpectator(std::uint8_t spectatorId, std::string_view reason) {
    const auto it = spectatorSockets_.find(spectatorId);
    if (it == spectatorSockets_.end()) {
        return false;
    }
    QTcpSocket* sock = it->second;
    spectatorSockets_.erase(it);
    spectatorNames_.erase(spectatorId);
    liveSpectatorIds_.erase(spectatorId);
    if (activeSpectatorSync_ && activeSpectatorSync_->specId == spectatorId) {
        activeSpectatorSync_.reset();
    }
    if (sock) {
        authenticatedTcpSockets_.erase(sock);
        tcpSpectatorIds_.erase(sock);
        tcpRxBuffers_.erase(sock);
        sock->disconnect(this);
        sendDirectRejectAndClose(std::nullopt, sock, reason);
        sock->deleteLater();
    }
    Q_EMIT spectatorDisconnected(spectatorId);
    return true;
}

bool QtLockstepHostServer::broadcastServerChat(std::string_view message) {
    if (!isListening() || message.empty()) {
        return false;
    }
    Pe32LockstepPacket chat;
    chat.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientChatMessage);
    chat.senderSlot = 0;
    chat.text = pe32FormatChatLine("Server", message);
    broadcastPacket(chat);
    return true;
}

std::optional<QHostAddress> QtLockstepHostServer::peerAddress(std::uint8_t peerSlot) const {
    if (const auto it = tcpPeers_.find(peerSlot); it != tcpPeers_.end() && it->second) {
        return it->second->peerAddress();
    }
    if (const auto it = udpPeers_.find(peerSlot); it != udpPeers_.end()) {
        return it->second.address;
    }
    return std::nullopt;
}

bool QtLockstepHostServer::banAddress(const QHostAddress& address) {
    const QString key = canonicalIpKey(address);
    if (key.isEmpty()) {
        return false;
    }
    return bannedIps_.insert(key).second;
}

bool QtLockstepHostServer::unbanAddress(const QHostAddress& address) {
    const QString key = canonicalIpKey(address);
    if (key.isEmpty()) {
        return false;
    }
    return bannedIps_.erase(key) > 0u;
}

bool QtLockstepHostServer::isAddressBanned(const QHostAddress& address) const {
    const QString key = canonicalIpKey(address);
    return !key.isEmpty() && bannedIps_.find(key) != bannedIps_.end();
}

std::vector<QString> QtLockstepHostServer::bannedAddresses() const {
    return std::vector<QString>(bannedIps_.begin(), bannedIps_.end());
}

std::map<std::uint8_t, QString> QtLockstepHostServer::spectatorNames() const {
    std::map<std::uint8_t, QString> out;
    for (const auto& [id, name] : spectatorNames_) {
        out[id] = QString::fromStdString(name);
    }
    return out;
}

void QtLockstepHostServer::resetForNewMatch() {
    host_.resetForNewMatch();
    activeRejoin_.reset();
    reconnectingTcpPeers_.clear();
    activeSpectatorSync_.reset();
    for (auto& [specId, sock] : spectatorSockets_) {
        if (sock) {
            tcpSpectatorIds_.erase(sock);
            tcpRxBuffers_.erase(sock);
            sock->disconnect(this);
            sock->close();
            sock->deleteLater();
        }
    }
    spectatorSockets_.clear();
    tcpSpectatorIds_.clear();
    spectatorNames_.clear();
    liveSpectatorIds_.clear();
    faultAlreadyDropped_ = false;
    droppedScheduledKeys_.clear();
}

void QtLockstepHostServer::sendDirectRejectAndClose(const std::optional<UdpEndpoint>& udpFrom,
                                                    QTcpSocket* tcpFrom,
                                                    std::string_view reason) {
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientSessionControl);
    pkt.senderSlot = 0;
    pkt.text = "{\"k\":\"reject\",\"r\":\"";
    for (char ch : reason) {
        if (ch == '"' || ch == '\\') {
            pkt.text.push_back('\\');
        }
        if (static_cast<unsigned char>(ch) >= 0x20u) {
            pkt.text.push_back(ch);
        }
    }
    pkt.text += "\"}";
    if (tcpFrom && tcpFrom->state() == QAbstractSocket::ConnectedState) {
        QByteArray framed;
        if (appendTcpFramedLockstepPacket(pkt, framed)) {
            tcpFrom->write(framed);
            tcpFrom->flush();
        }
        tcpFrom->disconnectFromHost();
    } else if (udpFrom.has_value() && udpSocket_) {
        std::vector<std::uint8_t> bytes;
        if (encodeLockstepPacket(pkt, bytes)) {
            udpSocket_->writeDatagram(reinterpret_cast<const char*>(bytes.data()),
                                      static_cast<qint64>(bytes.size()),
                                      udpFrom->address, udpFrom->port);
        }
    }
}

void QtLockstepHostServer::setFaultConfig(const LockstepHostFaultConfig& faults) {
    faults_ = faults;
    faultAlreadyDropped_ = false;
    droppedScheduledKeys_.clear();
}

void QtLockstepHostServer::setWanImpairment(const LockstepWanImpairmentConfig& wan) {
    wanImpairment_ = wan;
    wanPrngState_ =
        (static_cast<std::uint64_t>(wan.seed) << 32u) ^ 0x9e3779b97f4a7c15ULL;
    if (wanPrngState_ == 0u) {
        wanPrngState_ = 0x51a7beef12345678ULL;
    }
    wanTcpNextDeliverMs_.clear();
}

std::uint64_t QtLockstepHostServer::nextWanPrng() {
    std::uint64_t z = (wanPrngState_ += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30u)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27u)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31u);
}

double QtLockstepHostServer::nextWanUnit() {
    return static_cast<double>(nextWanPrng() >> 11u) * (1.0 / 9007199254740992.0);
}

std::uint32_t QtLockstepHostServer::sampleWanDelayMs(bool allowReorder) {
    if (!wanImpairment_.enabled) {
        return 0u;
    }
    std::int64_t d = static_cast<std::int64_t>(wanImpairment_.baseLatencyMs);
    if (wanImpairment_.jitterMs > 0u) {
        const std::int64_t j = static_cast<std::int64_t>(wanImpairment_.jitterMs);
        const std::int64_t span = 2 * j + 1;
        const std::int64_t offset = static_cast<std::int64_t>(nextWanPrng() % static_cast<std::uint64_t>(span)) - j;
        d += offset;
    }
    if (allowReorder && wanImpairment_.udpReorderPct > 0.0 &&
        nextWanUnit() * 100.0 < wanImpairment_.udpReorderPct) {
        d += static_cast<std::int64_t>(std::max<std::uint32_t>(15u, wanImpairment_.jitterMs + 20u));
    }
    return static_cast<std::uint32_t>(std::max<std::int64_t>(0, d));
}

void QtLockstepHostServer::setPeerInactivityTimeoutMs(std::uint32_t timeoutMs) {
    inactivityTimeoutMs_ = timeoutMs;
    if (!isListening()) {
        inactivityTimer_.stop();
        return;
    }
    if (inactivityTimeoutMs_ == 0u) {
        inactivityTimer_.stop();
    } else {
        const auto interval = std::clamp<std::uint32_t>(inactivityTimeoutMs_ / 4u, 25u, 1000u);
        inactivityTimer_.start(static_cast<int>(interval));
    }
}

bool QtLockstepHostServer::startListening(const QHostAddress& address,
                                          std::uint16_t port,
                                          std::string* error) {
    stop();
    serverClock_.restart();
    if (mode_ == LockstepNetMode::Udp) {
        udpSocket_ = std::make_unique<QUdpSocket>(this);
        connect(udpSocket_.get(), &QUdpSocket::readyRead, this,
                &QtLockstepHostServer::onUdpReadyRead);
        if (!udpSocket_->bind(address, port)) {
            const QString errStr = udpSocket_->errorString();
            if (error) {
                *error = errStr.toStdString();
            }
            Q_EMIT errorOccurred(errStr);
            udpSocket_.reset();
            return false;
        }
        if (inactivityTimeoutMs_ > 0u) {
            const auto interval =
                std::clamp<std::uint32_t>(inactivityTimeoutMs_ / 4u, 25u, 1000u);
            inactivityTimer_.start(static_cast<int>(interval));
        }
        return true;
    }

    tcpServer_ = std::make_unique<TlsTcpServer>(this);
    if (tlsConfig_.enabled) {
        QString tlsErr;
        if (!tcpServer_->configureTls(tlsConfig_, &tlsErr)) {
            if (error) {
                *error = tlsErr.toStdString();
            }
            Q_EMIT errorOccurred(tlsErr);
            tcpServer_.reset();
            return false;
        }
    }
    connect(tcpServer_.get(), &TlsTcpServer::tlsErrorOccurred, this,
            [this](const QString& reason) { Q_EMIT errorOccurred(reason); });
    connect(tcpServer_.get(), &QTcpServer::newConnection, this,
            &QtLockstepHostServer::onTcpNewConnection);
    if (!tcpServer_->listen(address, port)) {
        const QString errStr = tcpServer_->errorString();
        if (error) {
            *error = errStr.toStdString();
        }
        Q_EMIT errorOccurred(errStr);
        tcpServer_.reset();
        return false;
    }
    if (mode_ == LockstepNetMode::Hybrid) {
        const std::uint16_t boundPort = tcpServer_->serverPort();
        udpSocket_ = std::make_unique<QUdpSocket>(this);
        connect(udpSocket_.get(), &QUdpSocket::readyRead, this,
                &QtLockstepHostServer::onUdpReadyRead);
        if (udpSocket_->bind(address, boundPort)) {
            hybridUdpListening_ = true;
        } else {
            // UDP bind failed (e.g. port in use): gracefully continue in TCP-only mode.
            udpSocket_.reset();
            hybridUdpListening_ = false;
        }
    }
    if (inactivityTimeoutMs_ > 0u) {
        const auto interval = std::clamp<std::uint32_t>(inactivityTimeoutMs_ / 4u, 25u, 1000u);
        inactivityTimer_.start(static_cast<int>(interval));
    }
    return true;
}

void QtLockstepHostServer::stop() {
    ++wanGeneration_;
    wanTcpNextDeliverMs_.clear();
    inactivityTimer_.stop();
    hybridUdpListening_ = false;
    if (udpSocket_) {
        udpSocket_->close();
        udpSocket_.reset();
    }
    for (auto& [sock, _] : tcpRxBuffers_) {
        if (sock) {
            sock->disconnect(this);
            sock->close();
            sock->deleteLater();
        }
    }
    tcpRxBuffers_.clear();
    tcpSocketSlots_.clear();
    tcpPeers_.clear();
    reconnectingTcpPeers_.clear();
    activeRejoin_.reset();
    spectatorSockets_.clear();
    tcpSpectatorIds_.clear();
    spectatorNames_.clear();
    liveSpectatorIds_.clear();
    authenticatedTcpSockets_.clear();
    activeSpectatorSync_.reset();
    udpPeers_.clear();
    peerLastSeenMs_.clear();
    peerRttMs_.clear();
    peerTeams_.clear();
    peerUdpTokens_.clear();
    peerUdpReady_.clear();
    if (tcpServer_) {
        tcpServer_->close();
        tcpServer_.reset();
    }
}

bool QtLockstepHostServer::isListening() const {
    if (mode_ == LockstepNetMode::Udp) {
        return udpSocket_ && udpSocket_->state() == QAbstractSocket::BoundState;
    }
    return tcpServer_ && tcpServer_->isListening();
}

bool QtLockstepHostServer::isPeerUsingUdpFastPath(std::uint8_t peerSlot) const {
    if (mode_ == LockstepNetMode::Udp) {
        return udpPeers_.find(peerSlot) != udpPeers_.end();
    }
    if (mode_ != LockstepNetMode::Hybrid) {
        return false;
    }
    const auto it = peerUdpReady_.find(peerSlot);
    return it != peerUdpReady_.end() && it->second &&
           udpPeers_.find(peerSlot) != udpPeers_.end();
}

void QtLockstepHostServer::sendHybridUdpTokenToPeer(std::uint8_t peerSlot) {
    if (mode_ != LockstepNetMode::Hybrid || !hybridUdpListening_ || !tcpServer_) {
        return;
    }
    const std::uint64_t rawToken = QRandomGenerator::system()->generate64();
    std::ostringstream oss;
    oss << std::hex << std::setfill('0') << std::setw(16) << rawToken;
    const std::string tokenHex = oss.str();
    peerUdpTokens_[peerSlot] = tokenHex;
    peerUdpReady_[peerSlot] = false;

    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
    pkt.senderSlot = 0;
    pkt.sequence = 0;
    // Leave targetFrame == 0 when UDP shares the TCP listen port so clients behind
    // NAT port-forwarding or relay bridges send UDP to their connected hostPort_.
    pkt.targetFrame = (udpSocket_ && udpSocket_->localPort() != tcpServer_->serverPort())
                          ? udpSocket_->localPort()
                          : 0u;
    pkt.text = "UDPTK:" + tokenHex;
    (void)sendTcpPacketToPeer(peerSlot, pkt);
}

std::uint16_t QtLockstepHostServer::listenPort() const {
    if (mode_ == LockstepNetMode::Udp) {
        return udpSocket_ ? udpSocket_->localPort() : 0u;
    }
    return tcpServer_ ? tcpServer_->serverPort() : 0u;
}

QHostAddress QtLockstepHostServer::listenAddress() const {
    if (mode_ == LockstepNetMode::Udp) {
        return udpSocket_ ? udpSocket_->localAddress() : QHostAddress{};
    }
    return tcpServer_ ? tcpServer_->serverAddress() : QHostAddress{};
}

bool QtLockstepHostServer::broadcastSessionControl(std::string_view text) {
    if (!isListening()) {
        return false;
    }
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientSessionControl);
    pkt.senderSlot = 0;
    pkt.text.assign(text.data(), text.size());
    broadcastPacket(pkt);
    return true;
}

bool QtLockstepHostServer::sendSessionControlToPeer(std::uint8_t peerSlot,
                                                    std::string_view text) {
    if (!isListening()) {
        return false;
    }
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientSessionControl);
    pkt.senderSlot = 0;
    pkt.text.assign(text.data(), text.size());
    return sendPacketToPeer(peerSlot, pkt, /*isResendReply=*/false);
}

bool QtLockstepHostServer::sendSessionControlToSpectator(std::uint8_t spectatorId,
                                                         std::string_view text) {
    if (!isListening()) {
        return false;
    }
    const auto it = spectatorSockets_.find(spectatorId);
    if (it == spectatorSockets_.end() || !it->second) {
        return false;
    }
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientSessionControl);
    pkt.senderSlot = 0;
    pkt.text.assign(text.data(), text.size());
    return sendTcpPacketToSocket(it->second,
                                 static_cast<std::uint8_t>(kSpectatorSnapshotFlag | spectatorId),
                                 pkt);
}

std::optional<std::uint32_t> QtLockstepHostServer::peerRttMs(std::uint8_t peerSlot) const {
    const auto it = peerRttMs_.find(peerSlot);
    if (it == peerRttMs_.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::uint32_t QtLockstepHostServer::maxPeerRttMs() const {
    std::uint32_t maxRtt = 0u;
    for (const auto& [slot, rtt] : peerRttMs_) {
        if (host_.isPeerConnected(slot)) {
            maxRtt = std::max(maxRtt, rtt);
        }
    }
    return maxRtt;
}

void QtLockstepHostServer::onUdpReadyRead() {
    while (udpSocket_ && udpSocket_->hasPendingDatagrams()) {
        const QNetworkDatagram dg = udpSocket_->receiveDatagram();
        if (!dg.isValid()) {
            continue;
        }
        if (mode_ == LockstepNetMode::Hybrid && hybridUdpDropAll_) {
            continue;
        }
        const QByteArray data = dg.data();
        Pe32LockstepPacket pkt;
        std::string err;
        if (!decodeLockstepPacket(reinterpret_cast<const std::uint8_t*>(data.constData()),
                                  static_cast<std::size_t>(data.size()), pkt, &err)) {
            ++stats_.rejectedPackets;
            Q_EMIT packetRejected(QString::fromStdString(err));
            continue;
        }
        ++stats_.rxPackets;
        const UdpEndpoint ep{dg.senderAddress(), static_cast<std::uint16_t>(dg.senderPort())};
        if (isAddressBanned(ep.address)) {
            ++stats_.rejectedPackets;
            continue;
        }

        if (mode_ == LockstepNetMode::Hybrid) {
            // Hybrid UDP only accepts:
            //  1) Authenticated UPING:<token> probes (to establish/keep-alive UDP fast-path)
            //  2) LockstepFrame (1) & HostResendRequest (19) from an already-authenticated endpoint
            if (pkt.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify) &&
                pkt.text.rfind("UPING:", 0) == 0) {
                const std::string token = pkt.text.substr(6);
                const auto tokIt = peerUdpTokens_.find(pkt.senderSlot);
                const bool hasTcpPeer =
                    tcpPeers_.find(pkt.senderSlot) != tcpPeers_.end() ||
                    reconnectingTcpPeers_.find(pkt.senderSlot) != reconnectingTcpPeers_.end();
                if (pkt.senderSlot < 1u || pkt.senderSlot > kPe32LockstepMaxPeers ||
                    !hasTcpPeer ||
                    tokIt == peerUdpTokens_.end() || tokIt->second.empty() ||
                    tokIt->second != token) {
                    ++stats_.rejectedPackets;
                    Q_EMIT packetRejected(QStringLiteral("invalid Hybrid UDP session token"));
                    continue;
                }
                const bool wasReady = peerUdpReady_[pkt.senderSlot];
                udpPeers_[pkt.senderSlot] = ep;
                peerUdpReady_[pkt.senderSlot] = true;
                peerLastSeenMs_[pkt.senderSlot] = serverClock_.elapsed();
                if (pkt.targetFrame != 0xffffffffu) {
                    peerRttMs_[pkt.senderSlot] = pkt.targetFrame;
                    Q_EMIT peerRttUpdated(pkt.senderSlot, pkt.targetFrame);
                }
                std::uint32_t waitMask = 0u;
                if (const auto oldest = host_.oldestPendingFrame()) {
                    waitMask = host_.missingPeerMaskForFrame(*oldest);
                }
                Pe32LockstepPacket pong;
                pong.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
                pong.senderSlot = 0;
                pong.sequence = pkt.sequence;
                pong.targetFrame = waitMask;
                pong.text = "UPONG";
                (void)sendUdpPacketToEndpoint(ep, pong);
                if (!wasReady) {
                    Q_EMIT peerUdpFastPathChanged(pkt.senderSlot, true);
                }
                continue;
            }
            const bool allowedUdpOpcode =
                (pkt.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame) ||
                 pkt.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::HostResendRequest));
            const auto epIt = udpPeers_.find(pkt.senderSlot);
            if (!allowedUdpOpcode || !peerUdpReady_[pkt.senderSlot] ||
                epIt == udpPeers_.end() || !(epIt->second == ep)) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(QStringLiteral("unauthenticated Hybrid UDP packet rejected"));
                continue;
            }
        }

        handleIncomingPacket(pkt, ep, nullptr);
    }
}

void QtLockstepHostServer::onTcpNewConnection() {
    while (tcpServer_ && tcpServer_->hasPendingConnections()) {
        QTcpSocket* sock = tcpServer_->nextPendingConnection();
        if (!sock) {
            continue;
        }
        if (isAddressBanned(sock->peerAddress())) {
            ++stats_.rejectedPackets;
            Q_EMIT packetRejected(QStringLiteral("rejected connection from banned IP"));
            sendDirectRejectAndClose(std::nullopt, sock, "Banned from this server");
            sock->deleteLater();
            continue;
        }
        if (tcpRxBuffers_.size() >= kMaxTcpConnections) {
            ++stats_.rejectedPackets;
            Q_EMIT packetRejected(QStringLiteral("max TCP connections exceeded"));
            sock->disconnectFromHost();
            sock->deleteLater();
            continue;
        }
        sock->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        sock->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
        tcpRxBuffers_.emplace(sock, QByteArray{});
        connect(sock, &QTcpSocket::readyRead, this, &QtLockstepHostServer::onTcpClientReadyRead);
        connect(sock, &QTcpSocket::disconnected, this,
                &QtLockstepHostServer::onTcpClientDisconnected);
    }
}

void QtLockstepHostServer::onTcpClientReadyRead() {
    QPointer<QTcpSocket> sock = qobject_cast<QTcpSocket*>(sender());
    if (!sock) {
        return;
    }
    while (sock && sock->bytesAvailable() > 0) {
        auto it = tcpRxBuffers_.find(sock.data());
        if (it == tcpRxBuffers_.end()) {
            return;
        }
        const std::size_t currentSize = static_cast<std::size_t>(it->second.size());
        if (currentSize >= kMaxTcpRxBufferBytes) {
            ++stats_.rejectedPackets;
            Q_EMIT packetRejected(QStringLiteral("TCP receive buffer exceeded 16 KiB limit"));
            sock->disconnectFromHost();
            return;
        }
        const qint64 maxRead = static_cast<qint64>(kMaxTcpRxBufferBytes - currentSize);
        const QByteArray incoming = sock->read(maxRead);
        if (incoming.isEmpty()) {
            break;
        }
        it->second.append(incoming);
        for (;;) {
            if (!sock) {
                return;
            }
            auto cur = tcpRxBuffers_.find(sock.data());
            if (cur == tcpRxBuffers_.end()) {
                return;
            }
            Pe32LockstepPacket pkt;
            std::string err;
            const TcpPopStatus st = tryPopTcpFramedLockstepPacket(cur->second, pkt, &err);
            if (st == TcpPopStatus::NeedMoreBytes) {
                break;
            }
            if (st == TcpPopStatus::ProtocolError) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(QString::fromStdString(err));
                sock->disconnectFromHost();
                return;
            }
            ++stats_.rxPackets;
            handleIncomingPacket(pkt, std::nullopt, sock.data());
        }
    }
}

void QtLockstepHostServer::synthesizePeerDisconnect(std::uint8_t slot, bool timedOut) {
    peerLastSeenMs_.erase(slot);
    peerRttMs_.erase(slot);
    peerUdpTokens_.erase(slot);
    peerUdpReady_.erase(slot);
    udpPeers_.erase(slot);
    if (const auto tcpIt = tcpPeers_.find(slot); tcpIt != tcpPeers_.end()) {
        QTcpSocket* sock = tcpIt->second;
        tcpPeers_.erase(tcpIt);
        if (sock) {
            authenticatedTcpSockets_.erase(sock);
            tcpSocketSlots_.erase(sock);
            tcpRxBuffers_.erase(sock);
            sock->disconnect(this);
            sock->close();
            sock->deleteLater();
        }
    }

    if (!host_.isPeerConnected(slot)) {
        return;
    }
    Pe32LockstepPacket dcPkt;
    dcPkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::HostClientDisconnect);
    dcPkt.senderSlot = slot;
    std::vector<Pe32LockstepPacket> outPackets;
    if (host_.ingestClientPacket(dcPkt, outPackets)) {
        for (const auto& out : outPackets) {
            broadcastPacket(out);
            if (out.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame)) {
                Q_EMIT authoritativeFrameBroadcast(out.targetFrame);
            }
        }
    }
    if (timedOut) {
        Q_EMIT peerTimedOut(slot);
    }
    Q_EMIT peerDisconnected(slot);

    // If the disconnected peer was serving as snapshot donor for an in-flight rejoin,
    // fail over to another surviving peer (or abort the rejoin cleanly).
    if (activeRejoin_.has_value() && activeRejoin_->donorSlot == slot) {
        const auto nextDonor = host_.firstActivePeerSlot();
        if (nextDonor.has_value()) {
            activeRejoin_->donorSlot = *nextDonor;
            Pe32LockstepPacket req;
            req.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
            req.senderSlot = 0;
            req.sequence = activeRejoin_->targetSlot;
            req.text = "SNAP_REQ";
            (void)sendTcpPacketToPeer(*nextDonor, req);
        } else {
            const std::uint8_t targetSlot = activeRejoin_->targetSlot;
            activeRejoin_.reset();
            if (const auto rjIt = reconnectingTcpPeers_.find(targetSlot);
                rjIt != reconnectingTcpPeers_.end()) {
                QTcpSocket* rjSock = rjIt->second;
                reconnectingTcpPeers_.erase(rjIt);
                if (rjSock) {
                    tcpSocketSlots_.erase(rjSock);
                    tcpRxBuffers_.erase(rjSock);
                    sendDirectRejectAndClose(std::nullopt, rjSock,
                                             "No active peers left to sync match");
                }
            }
        }
    }
    if (activeSpectatorSync_.has_value() && activeSpectatorSync_->donorSlot == slot) {
        const auto nextDonor = host_.firstActivePeerSlot();
        if (nextDonor.has_value()) {
            activeSpectatorSync_->donorSlot = *nextDonor;
            Pe32LockstepPacket req;
            req.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
            req.senderSlot = 0;
            req.sequence = static_cast<std::uint32_t>(
                kSpectatorSnapshotFlag | activeSpectatorSync_->specId);
            req.text = "SNAP_REQ";
            (void)sendTcpPacketToPeer(*nextDonor, req);
        } else {
            const std::uint8_t specId = activeSpectatorSync_->specId;
            activeSpectatorSync_.reset();
            if (const auto spIt = spectatorSockets_.find(specId); spIt != spectatorSockets_.end()) {
                QTcpSocket* spSock = spIt->second;
                spectatorSockets_.erase(spIt);
                spectatorNames_.erase(specId);
                liveSpectatorIds_.erase(specId);
                if (spSock) {
                    tcpSpectatorIds_.erase(spSock);
                    tcpRxBuffers_.erase(spSock);
                    sendDirectRejectAndClose(std::nullopt, spSock,
                                             "No active players left to spectate");
                }
                Q_EMIT spectatorDisconnected(specId);
            }
        }
    }
}

void QtLockstepHostServer::onTcpClientDisconnected() {
    auto* sock = qobject_cast<QTcpSocket*>(sender());
    if (!sock) {
        return;
    }
    authenticatedTcpSockets_.erase(sock);
    if (const auto spIt = tcpSpectatorIds_.find(sock); spIt != tcpSpectatorIds_.end()) {
        const std::uint8_t specId = spIt->second;
        tcpSpectatorIds_.erase(spIt);
        spectatorSockets_.erase(specId);
        spectatorNames_.erase(specId);
        liveSpectatorIds_.erase(specId);
        if (activeSpectatorSync_.has_value() && activeSpectatorSync_->specId == specId) {
            activeSpectatorSync_.reset();
        }
        tcpRxBuffers_.erase(sock);
        sock->deleteLater();
        Q_EMIT spectatorDisconnected(specId);
        return;
    }
    for (auto it = reconnectingTcpPeers_.begin(); it != reconnectingTcpPeers_.end();) {
        if (it->second == sock) {
            const std::uint8_t slot = it->first;
            it = reconnectingTcpPeers_.erase(it);
            peerUdpTokens_.erase(slot);
            peerUdpReady_.erase(slot);
            udpPeers_.erase(slot);
            peerLastSeenMs_.erase(slot);
            if (activeRejoin_.has_value() && activeRejoin_->targetSlot == slot) {
                activeRejoin_.reset();
            }
        } else {
            ++it;
        }
    }
    std::vector<std::uint8_t> departedSlots;
    for (auto it = tcpPeers_.begin(); it != tcpPeers_.end();) {
        if (it->second == sock) {
            departedSlots.push_back(it->first);
            it = tcpPeers_.erase(it);
        } else {
            ++it;
        }
    }
    tcpSocketSlots_.erase(sock);
    tcpRxBuffers_.erase(sock);
    sock->deleteLater();

    // Synthesize HostClientDisconnect for any abruptly dropped TCP peer still active
    // in Pe32LockstepHost so surviving peers receive PlayerDrop and flush pending turns.
    for (std::uint8_t slot : departedSlots) {
        synthesizePeerDisconnect(slot, /*timedOut=*/false);
    }
}

void QtLockstepHostServer::onInactivityWatchdogTick() {
    if (inactivityTimeoutMs_ == 0u || !isListening()) {
        return;
    }
    const qint64 nowMs = serverClock_.elapsed();
    std::vector<std::uint8_t> expired;
    for (const auto& [slot, lastSeen] : peerLastSeenMs_) {
        if (host_.isPeerConnected(slot) &&
            (nowMs - lastSeen) >= static_cast<qint64>(inactivityTimeoutMs_)) {
            expired.push_back(slot);
        }
    }
    for (std::uint8_t slot : expired) {
        synthesizePeerDisconnect(slot, /*timedOut=*/true);
    }
}

void QtLockstepHostServer::handleIncomingPacket(const Pe32LockstepPacket& packet,
                                                const std::optional<UdpEndpoint>& udpFrom,
                                                QTcpSocket* tcpFrom) {
    Pe32LockstepPacket effectivePacket = packet;
    bool dynamicallyAssigned = false;

    // Optional room password handshake ("AUTH:<password>") before join/spectate.
    if (tcpFrom != nullptr &&
        effectivePacket.opcode ==
            static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify) &&
        effectivePacket.text.rfind("AUTH:", 0) == 0) {
        if (roomPassword_.isEmpty() ||
            effectivePacket.text.substr(5) == roomPassword_.toStdString()) {
            authenticatedTcpSockets_.insert(tcpFrom);
        } else {
            ++stats_.rejectedPackets;
            Q_EMIT packetRejected(QStringLiteral("incorrect room password"));
            sendDirectRejectAndClose(std::nullopt, tcpFrom, "Incorrect room password");
        }
        return;
    }

    if (tcpFrom != nullptr && !roomPassword_.isEmpty() &&
        authenticatedTcpSockets_.count(tcpFrom) == 0u) {
        const bool isJoinAttempt =
            effectivePacket.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionSetup) ||
            (effectivePacket.opcode ==
                 static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify) &&
             effectivePacket.text.rfind("SPEC_JOIN:", 0) == 0);
        if (isJoinAttempt) {
            ++stats_.rejectedPackets;
            Q_EMIT packetRejected(QStringLiteral("room password required"));
            sendDirectRejectAndClose(std::nullopt, tcpFrom, "Room password required");
            return;
        }
    }

    // Read-only Live Spectator join & snapshot-ack handling (never consumes a player slot).
    if (tcpFrom != nullptr) {
        if (const auto spIt = tcpSpectatorIds_.find(tcpFrom); spIt != tcpSpectatorIds_.end()) {
            const std::uint8_t specId = spIt->second;
            if (effectivePacket.opcode ==
                static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify)) {
                if (effectivePacket.text == "SPEC_ACK") {
                    if (!activeSpectatorSync_.has_value() ||
                        activeSpectatorSync_->specId != specId) {
                        return;
                    }
                    const std::uint32_t snapFrame = effectivePacket.targetFrame;
                    const std::string spName = activeSpectatorSync_->spectatorName;
                    const auto wanKey = static_cast<std::uint8_t>(kSpectatorSnapshotFlag | specId);

                    Pe32LockstepPacket goPkt;
                    goPkt.opcode =
                        static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
                    goPkt.senderSlot = 0;
                    goPkt.sequence = snapFrame;
                    goPkt.targetFrame = host_.latestAuthoritativeFrame();
                    goPkt.text = "SPEC_GO";
                    (void)sendTcpPacketToSocket(tcpFrom, wanKey, goPkt);

                    const auto catchUpFrames = host_.authoritativeFramesFrom(snapFrame);
                    for (const auto& cf : catchUpFrames) {
                        (void)sendTcpPacketToSocket(tcpFrom, wanKey, cf);
                    }
                    liveSpectatorIds_.insert(specId);
                    activeSpectatorSync_.reset();
                    Q_EMIT spectatorConnected(specId, QString::fromStdString(spName));
                    return;
                }
                if (effectivePacket.text == "PING") {
                    Pe32LockstepPacket pong;
                    pong.opcode =
                        static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
                    pong.senderSlot = 0;
                    pong.sequence = effectivePacket.sequence;
                    pong.targetFrame = 0u;
                    pong.text = "PONG";
                    (void)sendTcpPacketToSocket(
                        tcpFrom, static_cast<std::uint8_t>(kSpectatorSnapshotFlag | specId), pong);
                    return;
                }
            }
            if (effectivePacket.opcode ==
                    static_cast<std::uint8_t>(Pe32LockstepOpcode::HostChatBroadcast) &&
                effectivePacket.targetFrame == 0u && liveSpectatorIds_.count(specId) != 0u) {
                if (spectatorChatMuted_) {
                    Pe32LockstepPacket notice;
                    notice.opcode =
                        static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientChatMessage);
                    notice.senderSlot = 0;
                    notice.text = "[System]: Spectator chat is muted by Host";
                    (void)sendTcpPacketToSocket(
                        tcpFrom, static_cast<std::uint8_t>(kSpectatorSnapshotFlag | specId),
                        notice);
                    return;
                }
                const auto nameIt = spectatorNames_.find(specId);
                const std::string spName =
                    (nameIt != spectatorNames_.end() && !nameIt->second.empty())
                        ? nameIt->second
                        : ("Spectator " + std::to_string(specId));
                Pe32LockstepPacket spChat;
                spChat.opcode =
                    static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientChatMessage);
                spChat.senderSlot = 0;
                spChat.text = "[Spectator] " + pe32FormatChatLine(spName, effectivePacket.text);
                broadcastPacket(spChat);
                return;
            }
            // Spectators are strictly read-only: ignore/reject any player command opcodes.
            ++stats_.rejectedPackets;
            Q_EMIT packetRejected(QStringLiteral("read-only spectator sent non-spectator packet"));
            return;
        }
        if (effectivePacket.opcode ==
                static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify) &&
            effectivePacket.text.rfind("SPEC_JOIN:", 0) == 0 &&
            tcpSocketSlots_.find(tcpFrom) == tcpSocketSlots_.end()) {
            if (!host_.sessionStarted()) {
                ++stats_.rejectedPackets;
                sendDirectRejectAndClose(std::nullopt, tcpFrom,
                                         "Match has not started yet — wait for battle to begin");
                return;
            }
            if (activeRejoin_.has_value() || activeSpectatorSync_.has_value()) {
                ++stats_.rejectedPackets;
                sendDirectRejectAndClose(
                    std::nullopt, tcpFrom,
                    "Another snapshot sync is in progress; please retry in a moment");
                return;
            }
            std::uint8_t freeSpecId = 0u;
            for (std::uint8_t id = 1u; id <= kMaxSpectators; ++id) {
                if (spectatorSockets_.find(id) == spectatorSockets_.end()) {
                    freeSpecId = id;
                    break;
                }
            }
            if (freeSpecId == 0u) {
                ++stats_.rejectedPackets;
                sendDirectRejectAndClose(std::nullopt, tcpFrom, "Spectator slots are full");
                return;
            }
            const auto donorSlot = host_.firstActivePeerSlot();
            if (!donorSlot.has_value()) {
                ++stats_.rejectedPackets;
                sendDirectRejectAndClose(std::nullopt, tcpFrom, "No active players to spectate");
                return;
            }
            std::string spName = effectivePacket.text.substr(10);
            if (spName.empty()) {
                spName = "Spectator " + std::to_string(freeSpecId);
            }
            spectatorSockets_[freeSpecId] = tcpFrom;
            tcpSpectatorIds_[tcpFrom] = freeSpecId;
            spectatorNames_[freeSpecId] = spName;
            activeSpectatorSync_ = PendingSpectatorSync{freeSpecId, *donorSlot, spName, 0u};

            Pe32LockstepPacket okPkt;
            okPkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
            okPkt.senderSlot = 0;
            okPkt.targetFrame = freeSpecId;
            okPkt.text = "SPEC_OK";
            (void)sendTcpPacketToSocket(
                tcpFrom, static_cast<std::uint8_t>(kSpectatorSnapshotFlag | freeSpecId), okPkt);

            Q_EMIT spectatorJoining(freeSpecId, QString::fromStdString(spName));

            Pe32LockstepPacket snapReq;
            snapReq.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
            snapReq.senderSlot = 0;
            snapReq.sequence = static_cast<std::uint32_t>(kSpectatorSnapshotFlag | freeSpecId);
            snapReq.text = "SNAP_REQ";
            (void)sendTcpPacketToPeer(*donorSlot, snapReq);
            return;
        }
    }

    // Mid-game reconnect over TCP/Hybrid: reclaim a dropped human peer slot and initiate
    // compressed snapshot catch-up from a surviving donor peer.
    if (host_.sessionStarted() && tcpFrom != nullptr &&
        effectivePacket.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionSetup) &&
        tcpSocketSlots_.find(tcpFrom) == tcpSocketSlots_.end()) {
        std::uint8_t rejoinSlot = 0u;
        if (effectivePacket.senderSlot >= 1u &&
            effectivePacket.senderSlot <= kPe32LockstepMaxPeers &&
            host_.isPeerDroppedInMatch(effectivePacket.senderSlot)) {
            rejoinSlot = effectivePacket.senderSlot;
        } else if (effectivePacket.senderSlot == 0u) {
            if (const auto byName = host_.findDroppedMatchPeerByName(effectivePacket.text)) {
                rejoinSlot = *byName;
            }
        }
        if (rejoinSlot != 0u) {
            if (activeRejoin_.has_value() ||
                reconnectingTcpPeers_.find(rejoinSlot) != reconnectingTcpPeers_.end()) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(QStringLiteral("another reconnect is already in progress"));
                sendDirectRejectAndClose(
                    std::nullopt, tcpFrom,
                    "Another player is currently reconnecting; please retry in a moment");
                return;
            }
            const auto donorSlot = host_.firstActivePeerSlot();
            if (!donorSlot.has_value()) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(QStringLiteral("no active donor peer for reconnect"));
                sendDirectRejectAndClose(std::nullopt, tcpFrom,
                                         "No active peers available to sync match state");
                return;
            }
            const std::string peerName = effectivePacket.text.empty()
                                             ? host_.droppedMatchPeerName(rejoinSlot)
                                             : effectivePacket.text;
            reconnectingTcpPeers_[rejoinSlot] = tcpFrom;
            tcpSocketSlots_[tcpFrom] = rejoinSlot;
            peerLastSeenMs_[rejoinSlot] = serverClock_.elapsed();
            activeRejoin_ = PendingRejoin{rejoinSlot, *donorSlot, peerName, 0u};

            Pe32LockstepPacket setupAck;
            setupAck.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionSetup);
            setupAck.senderSlot = 0;
            setupAck.targetFrame = rejoinSlot;
            setupAck.text = peerName;
            (void)sendTcpPacketToPeer(rejoinSlot, setupAck);

            Pe32LockstepPacket rejoinTag;
            rejoinTag.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
            rejoinTag.senderSlot = 0;
            rejoinTag.targetFrame = rejoinSlot;
            rejoinTag.text = "REJOIN_SLOT";
            (void)sendTcpPacketToPeer(rejoinSlot, rejoinTag);

            if (mode_ == LockstepNetMode::Hybrid) {
                sendHybridUdpTokenToPeer(rejoinSlot);
            }

            Q_EMIT peerEndpointBound(rejoinSlot);
            Q_EMIT peerReconnecting(rejoinSlot, QString::fromStdString(peerName));

            Pe32LockstepPacket snapReq;
            snapReq.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
            snapReq.senderSlot = 0;
            snapReq.sequence = rejoinSlot;
            snapReq.text = "SNAP_REQ";
            (void)sendTcpPacketToPeer(*donorSlot, snapReq);
            return;
        }
    }

    // Optional dynamic slot assignment for unbound peers sending SessionSetup with senderSlot == 0.
    if (effectivePacket.senderSlot == 0u &&
        effectivePacket.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionSetup) &&
        dynamicMinSlot_ >= 1u && dynamicMaxSlot_ >= dynamicMinSlot_) {
        const bool alreadyBoundTcp =
            (tcpFrom != nullptr && tcpSocketSlots_.find(tcpFrom) != tcpSocketSlots_.end());
        bool alreadyBoundUdp = false;
        if (udpFrom.has_value()) {
            for (const auto& [_, ep] : udpPeers_) {
                if (ep == *udpFrom) {
                    alreadyBoundUdp = true;
                    break;
                }
            }
        }
        if (!alreadyBoundTcp && !alreadyBoundUdp) {
            if (host_.sessionStarted()) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(QStringLiteral("match already in progress"));
                sendDirectRejectAndClose(udpFrom, tcpFrom, "Match already in progress");
                return;
            }
            std::uint8_t freeSlot = 0u;
            for (std::uint8_t s = dynamicMinSlot_; s <= dynamicMaxSlot_; ++s) {
                if (!host_.isPeerConnected(s) &&
                    tcpPeers_.find(s) == tcpPeers_.end() &&
                    udpPeers_.find(s) == udpPeers_.end()) {
                    freeSlot = s;
                    break;
                }
            }
            if (freeSlot == 0u) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(QStringLiteral("lobby is full"));
                sendDirectRejectAndClose(udpFrom, tcpFrom, "Lobby is full");
                return;
            }
            effectivePacket.senderSlot = freeSlot;
            dynamicallyAssigned = true;
        }
    }

    if (effectivePacket.senderSlot < 1u || effectivePacket.senderSlot > kPe32LockstepMaxPeers) {
        ++stats_.rejectedPackets;
        Q_EMIT packetRejected(QStringLiteral("client packet senderSlot out of range"));
        return;
    }

    const bool isDisconnect =
        (effectivePacket.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::HostClientDisconnect));

    // Enforce 1-to-1 socket/endpoint <-> peerSlot binding so one peer cannot spoof
    // another player's orders, chat, or HostClientDisconnect.
    if (tcpFrom != nullptr) {
        const auto boundIt = tcpSocketSlots_.find(tcpFrom);
        if (boundIt != tcpSocketSlots_.end()) {
            if (boundIt->second != effectivePacket.senderSlot) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(QStringLiteral("senderSlot mismatch for bound TCP socket"));
                return;
            }
        } else {
            if (isDisconnect) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(QStringLiteral("unbound TCP socket attempted disconnect"));
                return;
            }
            const auto existing = tcpPeers_.find(effectivePacket.senderSlot);
            if (existing != tcpPeers_.end() && existing->second != tcpFrom) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(
                    QStringLiteral("peerSlot already bound to another TCP socket"));
                return;
            }
            tcpPeers_[effectivePacket.senderSlot] = tcpFrom;
            tcpSocketSlots_[tcpFrom] = effectivePacket.senderSlot;
            Q_EMIT peerEndpointBound(effectivePacket.senderSlot);
        }
    } else if (udpFrom.has_value()) {
        std::optional<std::uint8_t> endpointBoundSlot;
        for (const auto& [slot, ep] : udpPeers_) {
            if (ep == *udpFrom) {
                endpointBoundSlot = slot;
                break;
            }
        }
        if (endpointBoundSlot.has_value()) {
            if (*endpointBoundSlot != effectivePacket.senderSlot) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(QStringLiteral("senderSlot mismatch for bound UDP endpoint"));
                return;
            }
        } else {
            if (isDisconnect) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(QStringLiteral("unbound UDP endpoint attempted disconnect"));
                return;
            }
            const auto existing = udpPeers_.find(effectivePacket.senderSlot);
            if (existing != udpPeers_.end() && !(existing->second == *udpFrom)) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(
                    QStringLiteral("peerSlot already bound to another UDP endpoint"));
                return;
            }
            udpPeers_[effectivePacket.senderSlot] = *udpFrom;
            Q_EMIT peerEndpointBound(effectivePacket.senderSlot);
        }
    }

    if (!isDisconnect) {
        peerLastSeenMs_[effectivePacket.senderSlot] = serverClock_.elapsed();
    }

    // In Hybrid mode, an explicit "UDPFB" control message over TCP tells the host
    // that the peer intentionally fell back from UDP fast-path to TCP. (Pre-upgrade
    // in-flight TCP LockstepFrames must NOT demote an already-upgraded UDP fast-path.)
    if (mode_ == LockstepNetMode::Hybrid && tcpFrom != nullptr &&
        effectivePacket.opcode ==
            static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify) &&
        effectivePacket.text == "UDPFB") {
        auto itReady = peerUdpReady_.find(effectivePacket.senderSlot);
        if (itReady != peerUdpReady_.end() && itReady->second) {
            itReady->second = false;
            Q_EMIT peerUdpFastPathChanged(effectivePacket.senderSlot, false);
        }
        return;
    }

    // Intercept mid-game reconnect snapshot relay (donor -> host -> reconnecting peer)
    // and SNAP_ACK commit (reconnecting peer -> host).
    if (tcpFrom != nullptr &&
        effectivePacket.opcode ==
            static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify)) {
        if (effectivePacket.text.rfind("SNAP_HDR:", 0) == 0 ||
            effectivePacket.text.rfind("SNPC:", 0) == 0) {
            const bool isHdr = (effectivePacket.text.rfind("SNAP_HDR:", 0) == 0);
            const std::uint8_t targetByte =
                isHdr ? static_cast<std::uint8_t>(effectivePacket.sequence & 0xffu)
                      : static_cast<std::uint8_t>((effectivePacket.sequence >> 24u) & 0xffu);
            if ((targetByte & kSpectatorSnapshotFlag) != 0u) {
                const std::uint8_t specId = static_cast<std::uint8_t>(targetByte & 0x7fu);
                if (!activeSpectatorSync_.has_value() ||
                    effectivePacket.senderSlot != activeSpectatorSync_->donorSlot ||
                    specId != activeSpectatorSync_->specId) {
                    return;
                }
                if (isHdr) {
                    activeSpectatorSync_->snapshotFrame = effectivePacket.targetFrame;
                }
                const auto spIt = spectatorSockets_.find(specId);
                if (spIt != spectatorSockets_.end() && spIt->second) {
                    Pe32LockstepPacket relay = effectivePacket;
                    relay.senderSlot = 0;
                    (void)sendTcpPacketToSocket(spIt->second, targetByte, relay);
                }
                return;
            }
            if (!activeRejoin_.has_value() ||
                effectivePacket.senderSlot != activeRejoin_->donorSlot) {
                return;
            }
            if (targetByte != activeRejoin_->targetSlot) {
                return;
            }
            if (isHdr) {
                activeRejoin_->snapshotFrame = effectivePacket.targetFrame;
            }
            Pe32LockstepPacket relay = effectivePacket;
            relay.senderSlot = 0;
            (void)sendTcpPacketToPeer(targetByte, relay);
            return;
        }
        if (effectivePacket.text == "SNAP_ACK") {
            if (!activeRejoin_.has_value() ||
                effectivePacket.senderSlot != activeRejoin_->targetSlot) {
                return;
            }
            const std::uint8_t targetSlot = activeRejoin_->targetSlot;
            const std::string peerName = activeRejoin_->peerName;
            const std::uint32_t snapFrame = effectivePacket.targetFrame;
            const std::uint32_t clientDelay = std::clamp<std::uint32_t>(
                effectivePacket.sequence, 0u,
                static_cast<std::uint32_t>(kPe32MaxMessageDelayFrames));
            const std::uint32_t rejoinFrame =
                std::max(host_.highestKnownFrame() + 1u, snapFrame + clientDelay);

            std::vector<Pe32LockstepPacket> flushed;
            if (!host_.admitRejoiningPeer(targetSlot, peerName, rejoinFrame, flushed)) {
                return;
            }
            Pe32LockstepPacket goPkt;
            goPkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
            goPkt.senderSlot = 0;
            goPkt.sequence = snapFrame;
            goPkt.targetFrame = rejoinFrame;
            goPkt.text = "REJOIN_GO";
            (void)sendTcpPacketToPeer(targetSlot, goPkt);

            const auto catchUpFrames = host_.authoritativeFramesFrom(snapFrame);
            for (const auto& cf : catchUpFrames) {
                (void)sendTcpPacketToPeer(targetSlot, cf);
            }

            if (const auto rjIt = reconnectingTcpPeers_.find(targetSlot);
                rjIt != reconnectingTcpPeers_.end()) {
                tcpPeers_[targetSlot] = rjIt->second;
                reconnectingTcpPeers_.erase(rjIt);
            }
            activeRejoin_.reset();

            for (const auto& out : flushed) {
                broadcastPacket(out);
                if (out.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame)) {
                    Q_EMIT authoritativeFrameBroadcast(out.targetFrame);
                }
            }
            Q_EMIT peerRejoined(targetSlot, QString::fromStdString(peerName), rejoinFrame);
            return;
        }
    }

    // Intercept transport-level heartbeat PING (ClientResendNotify with text "PING").
    if (effectivePacket.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify) &&
        effectivePacket.text == "PING") {
        if (effectivePacket.targetFrame != 0xffffffffu) {
            peerRttMs_[effectivePacket.senderSlot] = effectivePacket.targetFrame;
            Q_EMIT peerRttUpdated(effectivePacket.senderSlot, effectivePacket.targetFrame);
        }
        std::uint32_t waitMask = 0u;
        if (const auto oldest = host_.oldestPendingFrame()) {
            waitMask = host_.missingPeerMaskForFrame(*oldest);
        }
        Pe32LockstepPacket pong;
        pong.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
        pong.senderSlot = 0;
        pong.sequence = effectivePacket.sequence;
        pong.targetFrame = waitMask;
        pong.text = "PONG";
        (void)sendPacketToPeer(effectivePacket.senderSlot, pong, /*isResendReply=*/true);
        return;
    }

    // Intercept client-to-host lobby/handshake session control JSON.
    if (effectivePacket.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientSessionControl)) {
        Q_EMIT peerSessionControl(effectivePacket.senderSlot,
                                  QString::fromStdString(effectivePacket.text));
        return;
    }

    // Intercept team-only chat (HostChatBroadcast with targetFrame == 1u):
    // deliver strictly to peers on the sender's team (+ live spectators), never enemy teams.
    if (effectivePacket.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::HostChatBroadcast) &&
        effectivePacket.targetFrame == 1u) {
        if (!host_.isPeerConnected(effectivePacket.senderSlot)) {
            return;
        }
        const auto teamIt = peerTeams_.find(effectivePacket.senderSlot);
        if (teamIt != peerTeams_.end() && teamIt->second >= 0) {
            const std::int8_t senderTeam = teamIt->second;
            const std::string senderName = host_.peerName(effectivePacket.senderSlot);
            Pe32LockstepPacket teamChat;
            teamChat.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientChatMessage);
            teamChat.senderSlot = 0;
            teamChat.targetFrame = 1u;
            teamChat.text = "[Allies] " + pe32FormatChatLine(senderName, effectivePacket.text);
            for (const auto& [slot, team] : peerTeams_) {
                if (team == senderTeam && host_.isPeerConnected(slot)) {
                    (void)sendPacketToPeer(slot, teamChat, /*isResendReply=*/false);
                }
            }
            if (!liveSpectatorIds_.empty()) {
                Pe32LockstepPacket specChat = teamChat;
                specChat.text = "[Team " + std::to_string(int(senderTeam) + 1) + "] " +
                                pe32FormatChatLine(senderName, effectivePacket.text);
                const std::vector<std::uint8_t> specIds(liveSpectatorIds_.begin(),
                                                        liveSpectatorIds_.end());
                for (std::uint8_t specId : specIds) {
                    if (const auto spIt = spectatorSockets_.find(specId);
                        spIt != spectatorSockets_.end() && spIt->second) {
                        (void)sendTcpPacketToSocket(
                            spIt->second,
                            static_cast<std::uint8_t>(kSpectatorSnapshotFlag | specId), specChat);
                    }
                }
            }
            return;
        }
        // FFA / no team assigned: fall through cleanly to standard All chat.
        effectivePacket.targetFrame = 0u;
    }

    const bool wasStarted = host_.sessionStarted();
    std::vector<Pe32LockstepPacket> outPackets;
    if (!host_.ingestClientPacket(effectivePacket, outPackets)) {
        return;
    }

    if (isDisconnect) {
        udpPeers_.erase(effectivePacket.senderSlot);
        peerUdpTokens_.erase(effectivePacket.senderSlot);
        peerUdpReady_.erase(effectivePacket.senderSlot);
        if (const auto tcpIt = tcpPeers_.find(effectivePacket.senderSlot); tcpIt != tcpPeers_.end()) {
            tcpSocketSlots_.erase(tcpIt->second);
            tcpPeers_.erase(tcpIt);
        }
        peerLastSeenMs_.erase(effectivePacket.senderSlot);
        peerRttMs_.erase(effectivePacket.senderSlot);
    }

    const bool isResend =
        (effectivePacket.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::HostResendRequest));
    if (isResend && outPackets.empty()) {
        // Authoritative frame is not ready yet: inform the waiting peer which slots are missing.
        const std::uint32_t missingMask = host_.missingPeerMaskForFrame(effectivePacket.targetFrame);
        if (missingMask != 0u) {
            Pe32LockstepPacket waitPkt;
            waitPkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
            waitPkt.senderSlot = 0;
            waitPkt.sequence = effectivePacket.targetFrame;
            waitPkt.targetFrame = missingMask;
            waitPkt.text = "WAIT";
            (void)sendPacketToPeer(effectivePacket.senderSlot, waitPkt, /*isResendReply=*/true);
        }
    }
    if (!wasStarted && host_.sessionStarted()) {
        Q_EMIT aboutToStartSession();
    }
    for (auto& out : outPackets) {
        if (isResend) {
            sendPacketToPeer(effectivePacket.senderSlot, out, /*isResendReply=*/true);
            Q_EMIT resendReplySent(effectivePacket.senderSlot, out.targetFrame);
        } else if (dynamicallyAssigned &&
                   out.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionSetup)) {
            out.targetFrame = effectivePacket.senderSlot;
            sendPacketToPeer(effectivePacket.senderSlot, out, /*isResendReply=*/false);
        } else {
            broadcastPacket(out);
            if (out.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame)) {
                Q_EMIT authoritativeFrameBroadcast(out.targetFrame);
            }
        }
    }

    if (isDisconnect) {
        Q_EMIT peerDisconnected(effectivePacket.senderSlot);
    }

    if (effectivePacket.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionSetup)) {
        if (mode_ == LockstepNetMode::Hybrid && tcpFrom != nullptr) {
            sendHybridUdpTokenToPeer(effectivePacket.senderSlot);
        }
        Q_EMIT peerSessionSetup(effectivePacket.senderSlot,
                                QString::fromStdString(effectivePacket.text));
    } else if (effectivePacket.opcode ==
               static_cast<std::uint8_t>(Pe32LockstepOpcode::HostLobbyReady)) {
        QString peerName;
        for (const auto& out : outPackets) {
            if (out.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientLobbyState)) {
                peerName = QString::fromStdString(out.text);
                break;
            }
        }
        Q_EMIT peerLobbyReady(effectivePacket.senderSlot, peerName);
    }

    if (!wasStarted && host_.sessionStarted()) {
        Q_EMIT sessionStarted();
    }
}

bool QtLockstepHostServer::sendUdpPacketToEndpoint(const UdpEndpoint& ep,
                                                   const Pe32LockstepPacket& packet) {
    if (!udpSocket_) {
        return false;
    }
    if (mode_ == LockstepNetMode::Hybrid && hybridUdpDropAll_) {
        return true;
    }
    if (wanImpairment_.enabled && wanImpairment_.udpPacketLossPct > 0.0 &&
        nextWanUnit() * 100.0 < wanImpairment_.udpPacketLossPct) {
        ++stats_.droppedInjectedPackets;
        return true;
    }
    std::vector<std::uint8_t> bytes;
    std::string err;
    if (!encodeLockstepPacket(packet, bytes, &err)) {
        Q_EMIT errorOccurred(QString::fromStdString(err));
        return false;
    }
    ++stats_.txPackets;
    ++stats_.udpTxPackets;
    const std::uint32_t delayMs = sampleWanDelayMs(/*allowReorder=*/true);
    if (delayMs > 0u) {
        const std::uint64_t gen = wanGeneration_;
        QByteArray payload(reinterpret_cast<const char*>(bytes.data()),
                           static_cast<qsizetype>(bytes.size()));
        QTimer::singleShot(static_cast<int>(delayMs), this,
                           [this, gen, ep, payload = std::move(payload)]() {
                               if (gen != wanGeneration_ || !udpSocket_) {
                                   return;
                               }
                               if (mode_ == LockstepNetMode::Hybrid && hybridUdpDropAll_) {
                                   return;
                               }
                               (void)udpSocket_->writeDatagram(payload, ep.address, ep.port);
                           });
        return true;
    }
    const qint64 written = udpSocket_->writeDatagram(
        reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()),
        ep.address, ep.port);
    if (written != static_cast<qint64>(bytes.size())) {
        Q_EMIT errorOccurred(udpSocket_->errorString());
        return false;
    }
    return true;
}

bool QtLockstepHostServer::sendTcpPacketToSocket(QTcpSocket* rawSock,
                                                 std::uint8_t wanQueueKey,
                                                 const Pe32LockstepPacket& packet) {
    if (!rawSock || rawSock->state() != QAbstractSocket::ConnectedState) {
        return false;
    }
    QPointer<QTcpSocket> sock = rawSock;
    QByteArray framed;
    std::string err;
    if (!appendTcpFramedLockstepPacket(packet, framed, &err)) {
        Q_EMIT errorOccurred(QString::fromStdString(err));
        return false;
    }
    ++stats_.txPackets;
    ++stats_.tcpTxPackets;
    if (wanImpairment_.enabled) {
        const std::uint32_t delayMs = sampleWanDelayMs(/*allowReorder=*/false);
        const qint64 now = serverClock_.elapsed();
        const qint64 deliverAt =
            std::max<qint64>(now + static_cast<qint64>(delayMs), wanTcpNextDeliverMs_[wanQueueKey]);
        wanTcpNextDeliverMs_[wanQueueKey] = deliverAt;
        const qint64 effDelay = std::max<qint64>(0, deliverAt - now);
        if (effDelay > 0) {
            const std::uint64_t gen = wanGeneration_;
            QTimer::singleShot(static_cast<int>(effDelay), this,
                               [this, gen, sock, framed = std::move(framed)]() {
                                   if (gen != wanGeneration_ || !sock ||
                                       sock->state() != QAbstractSocket::ConnectedState) {
                                       return;
                                   }
                                   (void)sock->write(framed);
                                   if (sock && sock->state() == QAbstractSocket::ConnectedState) {
                                       sock->flush();
                                   }
                               });
            return true;
        }
    }
    const qint64 written = sock->write(framed);
    if (sock && sock->state() == QAbstractSocket::ConnectedState) {
        sock->flush();
    }
    if (written != framed.size()) {
        Q_EMIT errorOccurred(sock ? sock->errorString() : QStringLiteral("TCP socket closed"));
        return false;
    }
    return true;
}

bool QtLockstepHostServer::sendTcpPacketToPeer(std::uint8_t peerSlot,
                                               const Pe32LockstepPacket& packet) {
    QTcpSocket* rawSock = nullptr;
    if (const auto it = tcpPeers_.find(peerSlot); it != tcpPeers_.end()) {
        rawSock = it->second;
    } else if (const auto rjIt = reconnectingTcpPeers_.find(peerSlot);
               rjIt != reconnectingTcpPeers_.end()) {
        rawSock = rjIt->second;
    }
    return sendTcpPacketToSocket(rawSock, peerSlot, packet);
}

bool QtLockstepHostServer::sendPacketToPeer(std::uint8_t peerSlot,
                                            const Pe32LockstepPacket& packet,
                                            bool isResendReply) {
    if (!isResendReply &&
        packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame)) {
        if (!faultAlreadyDropped_ && faults_.dropFrame.has_value() &&
            packet.targetFrame == *faults_.dropFrame && peerSlot == faults_.dropPeerSlot) {
            faultAlreadyDropped_ = true;
            ++stats_.droppedInjectedPackets;
            return true;
        }
        const std::pair<std::uint32_t, std::uint8_t> key{packet.targetFrame, peerSlot};
        if (droppedScheduledKeys_.find(key) == droppedScheduledKeys_.end() &&
            std::find(faults_.dropSchedule.begin(), faults_.dropSchedule.end(), key) !=
                faults_.dropSchedule.end()) {
            droppedScheduledKeys_.insert(key);
            ++stats_.droppedInjectedPackets;
            return true;
        }
    }

    if (mode_ == LockstepNetMode::Udp) {
        const auto it = udpPeers_.find(peerSlot);
        if (it == udpPeers_.end()) {
            return false;
        }
        return sendUdpPacketToEndpoint(it->second, packet);
    }

    if (mode_ == LockstepNetMode::Hybrid &&
        packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame) &&
        isPeerUsingUdpFastPath(peerSlot)) {
        const auto it = udpPeers_.find(peerSlot);
        if (it != udpPeers_.end()) {
            return sendUdpPacketToEndpoint(it->second, packet);
        }
    }

    return sendTcpPacketToPeer(peerSlot, packet);
}

void QtLockstepHostServer::broadcastPacket(const Pe32LockstepPacket& packet) {
    // Snapshot recipient slots before iterating: flush() on a broken TCP peer can
    // synchronously fire onTcpClientDisconnected() and erase from tcpPeers_.
    std::vector<std::uint8_t> slots;
    if (mode_ == LockstepNetMode::Udp) {
        slots.reserve(udpPeers_.size());
        for (const auto& [slot, _] : udpPeers_) {
            slots.push_back(slot);
        }
    } else {
        slots.reserve(tcpPeers_.size());
        for (const auto& [slot, _] : tcpPeers_) {
            slots.push_back(slot);
        }
    }
    for (std::uint8_t slot : slots) {
        sendPacketToPeer(slot, packet, /*isResendReply=*/false);
    }
    if (!liveSpectatorIds_.empty() &&
        (packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame) ||
         packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientChatMessage) ||
         packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientHostDisconnect))) {
        const std::vector<std::uint8_t> specIds(liveSpectatorIds_.begin(), liveSpectatorIds_.end());
        for (std::uint8_t specId : specIds) {
            if (const auto spIt = spectatorSockets_.find(specId);
                spIt != spectatorSockets_.end() && spIt->second) {
                (void)sendTcpPacketToSocket(
                    spIt->second, static_cast<std::uint8_t>(kSpectatorSnapshotFlag | specId),
                    packet);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// QtLockstepPeerClient
// ---------------------------------------------------------------------------

QtLockstepPeerClient::QtLockstepPeerClient(std::uint8_t peerSlot,
                                           LockstepNetMode mode,
                                           Pe32LockstepTransport pe32Transport,
                                           Pe32NetworkConfig config,
                                           QObject* parent)
    : QObject(parent),
      mode_(mode),
      client_(peerSlot, pe32Transport, std::move(config)) {
    clientClock_.start();
    connect(&resendTimer_, &QTimer::timeout, this, &QtLockstepPeerClient::onResendTimerTick);
    connect(&heartbeatTimer_, &QTimer::timeout, this, &QtLockstepPeerClient::onHeartbeatTimerTick);
    connect(&udpProbeRetryTimer_, &QTimer::timeout, this,
            &QtLockstepPeerClient::onUdpProbeRetryTick);
}

QtLockstepPeerClient::~QtLockstepPeerClient() {
    disconnectFromHost();
}

LockstepNetMode QtLockstepPeerClient::activeDataMode() const {
    if (mode_ == LockstepNetMode::Udp) {
        return LockstepNetMode::Udp;
    }
    if (mode_ == LockstepNetMode::Hybrid && udpFastPathActive_) {
        return LockstepNetMode::Udp;
    }
    return LockstepNetMode::Tcp;
}

bool QtLockstepPeerClient::isUdpFastPathActive() const {
    return activeDataMode() == LockstepNetMode::Udp;
}

void QtLockstepPeerClient::setHybridUdpFallbackMs(std::uint32_t fallbackMs) {
    udpFallbackMs_ = std::max<std::uint32_t>(100u, fallbackMs);
}

void QtLockstepPeerClient::setHeartbeatIntervalMs(std::uint32_t intervalMs) {
    heartbeatIntervalMs_ = intervalMs;
    if (!isConnected() || heartbeatIntervalMs_ == 0u) {
        heartbeatTimer_.stop();
    } else {
        heartbeatTimer_.start(static_cast<int>(heartbeatIntervalMs_));
    }
}

void QtLockstepPeerClient::startHeartbeatIfEnabled() {
    if (heartbeatIntervalMs_ > 0u && isConnected()) {
        heartbeatTimer_.start(static_cast<int>(heartbeatIntervalMs_));
    }
}

bool QtLockstepPeerClient::connectToHost(const QHostAddress& hostAddress,
                                         std::uint16_t hostPort,
                                         std::string* error) {
    disconnectFromHost();
    hostAddress_ = hostAddress;
    hostPort_ = hostPort;
    clientClock_.restart();

    if (mode_ == LockstepNetMode::Udp) {
        udpSocket_ = std::make_unique<QUdpSocket>(this);
        connect(udpSocket_.get(), &QUdpSocket::readyRead, this,
                &QtLockstepPeerClient::onUdpReadyRead);
        const QHostAddress bindAddr =
            (hostAddress.protocol() == QAbstractSocket::IPv6Protocol)
                ? QHostAddress::AnyIPv6
                : QHostAddress::AnyIPv4;
        if (!udpSocket_->bind(bindAddr, 0)) {
            const QString errStr = udpSocket_->errorString();
            if (error) {
                *error = errStr.toStdString();
            }
            Q_EMIT errorOccurred(errStr);
            udpSocket_.reset();
            return false;
        }
        udpConnected_ = true;
        startHeartbeatIfEnabled();
        Q_EMIT connected();
        return true;
    }

    QString tlsErr;
    tcpSocket_ = createClientTcpSocket(tlsConfig_, this, &tlsErr);
    if (!tcpSocket_) {
        if (error) {
            *error = tlsErr.toStdString();
        }
        Q_EMIT errorOccurred(tlsErr);
        return false;
    }
    tcpSocket_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    tcpSocket_->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
#ifndef QT_NO_SSL
    if (tlsConfig_.enabled) {
        if (auto* sslSock = qobject_cast<QSslSocket*>(tcpSocket_.get())) {
            connect(sslSock, &QSslSocket::encrypted, this,
                    &QtLockstepPeerClient::onTcpConnected);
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
        connect(tcpSocket_.get(), &QTcpSocket::connected, this,
                &QtLockstepPeerClient::onTcpConnected);
    }
    connect(tcpSocket_.get(), &QTcpSocket::disconnected, this,
            &QtLockstepPeerClient::onTcpDisconnected);
    connect(tcpSocket_.get(), &QTcpSocket::readyRead, this,
            &QtLockstepPeerClient::onTcpReadyRead);
    connect(tcpSocket_.get(), &QTcpSocket::errorOccurred, this,
            &QtLockstepPeerClient::onTcpErrorOccurred);
    if (mode_ == LockstepNetMode::Hybrid) {
        udpHostPort_ = hostPort;
        udpSocket_ = std::make_unique<QUdpSocket>(this);
        connect(udpSocket_.get(), &QUdpSocket::readyRead, this,
                &QtLockstepPeerClient::onUdpReadyRead);
        const QHostAddress bindAddr =
            (hostAddress.protocol() == QAbstractSocket::IPv6Protocol)
                ? QHostAddress::AnyIPv6
                : QHostAddress::AnyIPv4;
        if (udpSocket_->bind(bindAddr, 0)) {
            udpConnected_ = true;
        } else {
            udpSocket_.reset();
            udpConnected_ = false;
        }
    }
    connectClientTcpSocket(tcpSocket_.get(), tlsConfig_, hostAddress, hostPort);
    return true;
}

void QtLockstepPeerClient::disconnectFromHost() {
    stopStallResendWatcher();
    heartbeatTimer_.stop();
    udpProbeRetryTimer_.stop();
    pendingPingsMs_.clear();
    recentSentFrames_.clear();
    udpSessionToken_.clear();
    udpFastPathActive_ = false;
    udpProbeAttempts_ = 0;
    lastUdpRxMs_ = 0;
    waitingPeerMask_ = 0u;
    reconnectingMidGame_ = false;
    spectatorMode_ = false;
    spectatorId_ = 0;
    incomingSnapshot_ = IncomingSnapshotBuffer{};
    pendingReconnectSnapshot_.reset();
    udpConnected_ = false;
    if (udpSocket_) {
        udpSocket_->close();
        udpSocket_.reset();
    }
    if (tcpSocket_) {
        tcpSocket_->disconnect(this);
        tcpSocket_->close();
        tcpSocket_.reset();
    }
    tcpRxBuffer_.clear();
}

bool QtLockstepPeerClient::isConnected() const {
    if (mode_ == LockstepNetMode::Udp) {
        return udpConnected_ && udpSocket_ &&
               udpSocket_->state() == QAbstractSocket::BoundState;
    }
    if (!tcpSocket_ || tcpSocket_->state() != QAbstractSocket::ConnectedState) {
        return false;
    }
    if (tlsConfig_.enabled) {
        return isSocketEncrypted(tcpSocket_.get());
    }
    return true;
}

bool QtLockstepPeerClient::sendSessionSetup(std::string_view peerName) {
    if (!joinPassword_.isEmpty() && mode_ != LockstepNetMode::Udp) {
        Pe32LockstepPacket auth;
        auth.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
        auth.senderSlot = 0;
        auth.text = "AUTH:" + joinPassword_.toStdString();
        if (!sendPacketOverTcp(auth)) {
            return false;
        }
    }
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionSetup);
    pkt.senderSlot = client_.peerSlot();
    pkt.text = std::string(peerName);
    const bool ok = sendPacket(pkt);
    if (ok && heartbeatIntervalMs_ > 0u && client_.peerSlot() >= 1u) {
        (void)sendPing();
    }
    return ok;
}

bool QtLockstepPeerClient::sendSpectateSetup(std::string_view spectatorName) {
    if (!isConnected() || mode_ == LockstepNetMode::Udp) {
        return false;
    }
    if (!joinPassword_.isEmpty()) {
        Pe32LockstepPacket auth;
        auth.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
        auth.senderSlot = 0;
        auth.text = "AUTH:" + joinPassword_.toStdString();
        if (!sendPacketOverTcp(auth)) {
            return false;
        }
    }
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
    pkt.senderSlot = 0;
    pkt.text = "SPEC_JOIN:" + std::string(spectatorName);
    return sendPacketOverTcp(pkt);
}

void QtLockstepPeerClient::resetForNewMatch() {
    stopStallResendWatcher();
    recentSentFrames_.clear();
    waitingPeerMask_ = 0u;
    reconnectingMidGame_ = false;
    spectatorMode_ = false;
    spectatorId_ = 0;
    incomingSnapshot_ = IncomingSnapshotBuffer{};
    pendingReconnectSnapshot_.reset();
    client_.resetForNewMatch();
}

bool QtLockstepPeerClient::sendReconnectSnapshot(std::uint8_t targetSlot,
                                                 std::uint32_t snapshotFrame,
                                                 const QByteArray& rawSnapshotBytes,
                                                 bool paused) {
    const bool validPlayerTarget = (targetSlot >= 1u && targetSlot <= kPe32LockstepMaxPeers);
    const bool validSpecTarget =
        (targetSlot >= static_cast<std::uint8_t>(kSpectatorSnapshotFlag | 1u) &&
         targetSlot <= static_cast<std::uint8_t>(kSpectatorSnapshotFlag | kMaxSpectators));
    if (!isConnected() || mode_ == LockstepNetMode::Udp ||
        (!validPlayerTarget && !validSpecTarget) || rawSnapshotBytes.isEmpty()) {
        return false;
    }
    const QByteArray compressed = qCompress(rawSnapshotBytes, 6);
    if (compressed.isEmpty() ||
        static_cast<std::size_t>(compressed.size()) > kMaxReconnectSnapshotBytes) {
        return false;
    }
    const std::size_t compBytes = static_cast<std::size_t>(compressed.size());
    const std::size_t chunkCount =
        (compBytes + kReconnectSnapshotChunkBytes - 1u) / kReconnectSnapshotChunkBytes;
    const std::uint64_t hash = fnv1a64Bytes(compressed.constData(), compBytes);

    std::ostringstream hdrOss;
    hdrOss << "SNAP_HDR:" << compBytes << ':' << chunkCount << ':'
           << static_cast<std::size_t>(rawSnapshotBytes.size()) << ':'
           << (paused ? 1 : 0) << ':' << std::hex << std::setfill('0') << std::setw(16) << hash;

    Pe32LockstepPacket hdr;
    hdr.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
    hdr.senderSlot = client_.peerSlot();
    hdr.sequence = targetSlot;
    hdr.targetFrame = snapshotFrame;
    hdr.text = hdrOss.str();
    if (!sendPacketOverTcp(hdr)) {
        return false;
    }
    for (std::size_t i = 0; i < chunkCount; ++i) {
        const std::size_t off = i * kReconnectSnapshotChunkBytes;
        const std::size_t len = std::min(kReconnectSnapshotChunkBytes, compBytes - off);
        Pe32LockstepPacket chunkPkt;
        chunkPkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
        chunkPkt.senderSlot = client_.peerSlot();
        chunkPkt.sequence =
            (static_cast<std::uint32_t>(targetSlot) << 24u) | static_cast<std::uint32_t>(i);
        chunkPkt.targetFrame = snapshotFrame;
        chunkPkt.text.reserve(5u + len);
        chunkPkt.text.append("SNPC:", 5u);
        chunkPkt.text.append(compressed.constData() + off, len);
        if (!sendPacketOverTcp(chunkPkt)) {
            return false;
        }
    }
    return true;
}

bool QtLockstepPeerClient::confirmReconnectSnapshotApplied(std::uint32_t snapshotFrame,
                                                           bool paused) {
    if (!isConnected() || mode_ == LockstepNetMode::Udp || client_.peerSlot() == 0u) {
        return false;
    }
    recentSentFrames_.clear();
    waitingPeerMask_ = 0u;
    pendingReconnectSnapshot_.reset();
    client_.prepareForReconnect(snapshotFrame, paused);
    Pe32LockstepPacket ack;
    ack.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
    ack.senderSlot = client_.peerSlot();
    ack.sequence = static_cast<std::uint32_t>(std::max<std::int32_t>(0, client_.delayFrames()));
    ack.targetFrame = snapshotFrame;
    ack.text = "SNAP_ACK";
    return sendPacketOverTcp(ack);
}

bool QtLockstepPeerClient::confirmSpectatorSnapshotApplied(std::uint32_t snapshotFrame,
                                                           bool paused) {
    if (!isConnected() || mode_ == LockstepNetMode::Udp || !spectatorMode_) {
        return false;
    }
    recentSentFrames_.clear();
    waitingPeerMask_ = 0u;
    pendingReconnectSnapshot_.reset();
    client_.prepareForReconnect(snapshotFrame, paused);
    Pe32LockstepPacket ack;
    ack.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
    ack.senderSlot = 0;
    ack.sequence = spectatorId_;
    ack.targetFrame = snapshotFrame;
    ack.text = "SPEC_ACK";
    return sendPacketOverTcp(ack);
}

std::optional<QtLockstepPeerClient::PendingReconnectSnapshot>
QtLockstepPeerClient::takePendingReconnectSnapshot() {
    auto out = std::move(pendingReconnectSnapshot_);
    pendingReconnectSnapshot_.reset();
    return out;
}

bool QtLockstepPeerClient::sendSessionControl(std::string_view text) {
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientSessionControl);
    pkt.senderSlot = client_.peerSlot();
    pkt.text.assign(text.data(), text.size());
    return sendPacket(pkt);
}

bool QtLockstepPeerClient::sendPing() {
    if (!isConnected() || client_.peerSlot() == 0u) {
        return false;
    }
    const std::uint32_t seq = nextPingSequence_++;
    pendingPingsMs_[seq] = clientClock_.elapsed();
    while (pendingPingsMs_.size() > 16u) {
        pendingPingsMs_.erase(pendingPingsMs_.begin());
    }
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
    pkt.senderSlot = client_.peerSlot();
    pkt.sequence = seq;
    pkt.targetFrame = lastRttMs_.value_or(0xffffffffu);
    pkt.text = "PING";
    return sendPacket(pkt);
}

bool QtLockstepPeerClient::sendLobbyReady() {
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::HostLobbyReady);
    pkt.senderSlot = client_.peerSlot();
    return sendPacket(pkt);
}

bool QtLockstepPeerClient::sendChatMessage(std::string_view message) {
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::HostChatBroadcast);
    pkt.senderSlot = client_.peerSlot();
    pkt.targetFrame = 0u;
    pkt.text = std::string(message);
    return sendPacket(pkt);
}

bool QtLockstepPeerClient::sendTeamChatMessage(std::string_view message) {
    if (isSpectator()) {
        return false;
    }
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::HostChatBroadcast);
    pkt.senderSlot = client_.peerSlot();
    pkt.targetFrame = 1u;
    pkt.text = std::string(message);
    return sendPacket(pkt);
}

bool QtLockstepPeerClient::sendAlliedMinimapPing(std::int32_t x, std::int32_t y, std::int32_t z) {
    if (isSpectator() || client_.peerSlot() == 0u) {
        return false;
    }
    Pe32LockstepEvent ev;
    ev.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderSpecial);
    ev.peerSlot = client_.peerSlot();
    ev.arg0 = 1u; // Allied minimap ping
    ev.arg1 = x;
    ev.arg2 = y;
    ev.arg3 = z;
    return queueLocalEvent(ev);
}

bool QtLockstepPeerClient::sendDisconnect(std::uint32_t currentFrame) {
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::HostClientDisconnect);
    pkt.senderSlot = client_.peerSlot();
    pkt.targetFrame = currentFrame;
    return sendPacket(pkt);
}

bool QtLockstepPeerClient::sendUdpProbe() {
    if (mode_ != LockstepNetMode::Hybrid || !udpSocket_ || !udpConnected_ ||
        udpSessionToken_.empty() || client_.peerSlot() == 0u) {
        return false;
    }
    const std::uint32_t seq = nextPingSequence_++;
    pendingPingsMs_[seq] = clientClock_.elapsed();
    while (pendingPingsMs_.size() > 16u) {
        pendingPingsMs_.erase(pendingPingsMs_.begin());
    }
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
    pkt.senderSlot = client_.peerSlot();
    pkt.sequence = seq;
    pkt.targetFrame = lastRttMs_.value_or(0xffffffffu);
    pkt.text = "UPING:" + udpSessionToken_;
    return sendPacketOverUdp(pkt);
}

bool QtLockstepPeerClient::sendFramePacket(std::uint32_t currentFrame,
                                           std::uint32_t localPrngWord) {
    if (spectatorMode_ || !client_.shouldSendFramePacketFor(currentFrame)) {
        client_.recordLocalPrngWord(currentFrame, localPrngWord);
        return true;
    }
    const Pe32LockstepPacket pkt = client_.buildClientFramePacket(currentFrame, localPrngWord);
    if (mode_ == LockstepNetMode::Hybrid) {
        recentSentFrames_.push_back(pkt);
        while (recentSentFrames_.size() > 16u) {
            recentSentFrames_.erase(recentSentFrames_.begin());
        }
    }
    return sendPacket(pkt);
}

Pe32FrameExecuteReport QtLockstepPeerClient::executeFrame(
    std::uint32_t currentFrame,
    const Pe32LockstepClient::EventCallback& callback) {
    const Pe32FrameExecuteReport rep = client_.executeFrame(currentFrame, callback);
    if (rep.status == Pe32FrameExecuteStatus::PrngDesync) {
        Q_EMIT desyncDetected(QString::fromStdString(rep.diagnostic));
    }
    return rep;
}

void QtLockstepPeerClient::fallbackHybridToTcp(std::optional<std::uint32_t> stalledFrame) {
    if (mode_ != LockstepNetMode::Hybrid || !udpFastPathActive_) {
        return;
    }
    udpFastPathActive_ = false;
    udpProbeRetryTimer_.stop();
    Q_EMIT activeTransportChanged(LockstepNetMode::Tcp);

    // Explicitly notify the host over TCP so host-to-peer delivery demotes to TCP immediately.
    if (client_.peerSlot() >= 1u) {
        Pe32LockstepPacket fb;
        fb.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
        fb.senderSlot = client_.peerSlot();
        fb.text = "UDPFB";
        (void)sendPacketOverTcp(fb);
    }

    // Replay recent outgoing frames over TCP in case our own UDP frame packets were
    // dropped by the blackout before reaching the host (host safely ignores duplicates).
    for (const auto& cached : recentSentFrames_) {
        (void)sendPacketOverTcp(cached);
    }
    if (stalledFrame.has_value() && client_.peerSlot() >= 1u) {
        Pe32LockstepPacket req;
        req.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::HostResendRequest);
        req.senderSlot = client_.peerSlot();
        req.targetFrame = *stalledFrame;
        req.sequence = nextPingSequence_++;
        (void)sendPacketOverTcp(req);
    }
}

bool QtLockstepPeerClient::pollAndSendResendIfStalled(std::uint32_t currentFrame,
                                                      std::uint32_t elapsedStallMs) {
    if (mode_ == LockstepNetMode::Hybrid && udpFastPathActive_ &&
        elapsedStallMs >= udpFallbackMs_) {
        fallbackHybridToTcp(currentFrame);
        Q_EMIT resendRequested(currentFrame);
        return true;
    }
    const auto req = client_.pollResendRequest(currentFrame, elapsedStallMs);
    if (!req.has_value()) {
        return false;
    }
    const bool sent = sendPacket(*req);
    if (sent) {
        Q_EMIT resendRequested(currentFrame);
    }
    return sent;
}

void QtLockstepPeerClient::startStallResendWatcher(std::uint32_t waitingFrame,
                                                   std::uint32_t pollIntervalMs) {
    if (watchedFrame_.has_value() && *watchedFrame_ == waitingFrame && resendTimer_.isActive()) {
        return;
    }
    watchedFrame_ = waitingFrame;
    stallElapsed_.restart();
    resendTimer_.start(static_cast<int>(std::max<std::uint32_t>(5u, pollIntervalMs)));
}

void QtLockstepPeerClient::stopStallResendWatcher() {
    resendTimer_.stop();
    watchedFrame_.reset();
}

bool QtLockstepPeerClient::sendPacketOverUdp(const Pe32LockstepPacket& packet) {
    if (!udpSocket_ || !udpConnected_) {
        return false;
    }
    std::vector<std::uint8_t> bytes;
    std::string err;
    if (!encodeLockstepPacket(packet, bytes, &err)) {
        Q_EMIT errorOccurred(QString::fromStdString(err));
        return false;
    }
    const std::uint16_t destPort =
        (mode_ == LockstepNetMode::Hybrid && udpHostPort_ != 0u) ? udpHostPort_ : hostPort_;
    const qint64 written = udpSocket_->writeDatagram(
        reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()),
        hostAddress_, destPort);
    if (written != static_cast<qint64>(bytes.size())) {
        Q_EMIT errorOccurred(udpSocket_->errorString());
        return false;
    }
    ++stats_.txPackets;
    ++stats_.udpTxPackets;
    return true;
}

bool QtLockstepPeerClient::sendPacketOverTcp(const Pe32LockstepPacket& packet) {
    if (!tcpSocket_ || tcpSocket_->state() != QAbstractSocket::ConnectedState) {
        return false;
    }
    QByteArray framed;
    std::string err;
    if (!appendTcpFramedLockstepPacket(packet, framed, &err)) {
        Q_EMIT errorOccurred(QString::fromStdString(err));
        return false;
    }
    const qint64 written = tcpSocket_->write(framed);
    tcpSocket_->flush();
    if (written != framed.size()) {
        Q_EMIT errorOccurred(tcpSocket_->errorString());
        return false;
    }
    ++stats_.txPackets;
    ++stats_.tcpTxPackets;
    return true;
}

bool QtLockstepPeerClient::sendPacket(const Pe32LockstepPacket& packet) {
    if (mode_ == LockstepNetMode::Udp) {
        return sendPacketOverUdp(packet);
    }
    if (mode_ == LockstepNetMode::Hybrid && udpFastPathActive_ &&
        (packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame) ||
         packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::HostResendRequest))) {
        return sendPacketOverUdp(packet);
    }
    return sendPacketOverTcp(packet);
}

void QtLockstepPeerClient::onUdpReadyRead() {
    while (udpSocket_ && udpSocket_->hasPendingDatagrams()) {
        const QNetworkDatagram dg = udpSocket_->receiveDatagram();
        if (!dg.isValid()) {
            continue;
        }
        const QByteArray data = dg.data();
        Pe32LockstepPacket pkt;
        std::string err;
        if (!decodeLockstepPacket(reinterpret_cast<const std::uint8_t*>(data.constData()),
                                  static_cast<std::size_t>(data.size()), pkt, &err)) {
            ++stats_.rejectedPackets;
            Q_EMIT packetRejected(QString::fromStdString(err));
            continue;
        }
        ++stats_.rxPackets;
        lastUdpRxMs_ = clientClock_.elapsed();
        handleIncomingPacket(pkt, /*fromUdp=*/true);
    }
}

void QtLockstepPeerClient::onTcpConnected() {
    startHeartbeatIfEnabled();
    Q_EMIT connected();
}

void QtLockstepPeerClient::onTcpDisconnected() {
    stopStallResendWatcher();
    heartbeatTimer_.stop();
    udpProbeRetryTimer_.stop();
    Q_EMIT disconnected();
}

void QtLockstepPeerClient::onTcpReadyRead() {
    while (tcpSocket_ && tcpSocket_->bytesAvailable() > 0) {
        const std::size_t currentSize = static_cast<std::size_t>(tcpRxBuffer_.size());
        if (currentSize >= kMaxTcpRxBufferBytes) {
            ++stats_.rejectedPackets;
            Q_EMIT packetRejected(QStringLiteral("client TCP receive buffer exceeded 16 KiB limit"));
            tcpSocket_->disconnectFromHost();
            return;
        }
        const qint64 maxRead = static_cast<qint64>(kMaxTcpRxBufferBytes - currentSize);
        const QByteArray incoming = tcpSocket_->read(maxRead);
        if (incoming.isEmpty()) {
            break;
        }
        tcpRxBuffer_.append(incoming);
        for (;;) {
            if (!tcpSocket_) {
                return;
            }
            Pe32LockstepPacket pkt;
            std::string err;
            const TcpPopStatus st = tryPopTcpFramedLockstepPacket(tcpRxBuffer_, pkt, &err);
            if (st == TcpPopStatus::NeedMoreBytes) {
                break;
            }
            if (st == TcpPopStatus::ProtocolError) {
                ++stats_.rejectedPackets;
                Q_EMIT packetRejected(QString::fromStdString(err));
                tcpSocket_->disconnectFromHost();
                return;
            }
            ++stats_.rxPackets;
            handleIncomingPacket(pkt, /*fromUdp=*/false);
        }
    }
}

void QtLockstepPeerClient::onTcpErrorOccurred(QAbstractSocket::SocketError socketError) {
    if (socketError == QAbstractSocket::RemoteHostClosedError) {
        return;
    }
    if (tcpSocket_) {
        Q_EMIT errorOccurred(tcpSocket_->errorString());
    }
}

void QtLockstepPeerClient::onResendTimerTick() {
    if (!watchedFrame_.has_value()) {
        resendTimer_.stop();
        return;
    }
    const std::uint32_t frame = *watchedFrame_;
    if (client_.canAdvanceFrame(frame)) {
        stopStallResendWatcher();
        return;
    }
    const auto elapsed = static_cast<std::uint32_t>(std::max<qint64>(0, stallElapsed_.elapsed()));
    pollAndSendResendIfStalled(frame, elapsed);
}

void QtLockstepPeerClient::onHeartbeatTimerTick() {
    if (!isConnected()) {
        heartbeatTimer_.stop();
        return;
    }
    (void)sendPing();
    if (mode_ == LockstepNetMode::Hybrid && udpFastPathActive_) {
        const qint64 silenceMs = clientClock_.elapsed() - lastUdpRxMs_;
        const qint64 maxSilenceMs =
            std::max<qint64>(udpFallbackMs_, static_cast<qint64>(heartbeatIntervalMs_) * 2);
        if (silenceMs >= maxSilenceMs) {
            fallbackHybridToTcp(watchedFrame_);
        } else {
            (void)sendUdpProbe();
        }
    }
}

void QtLockstepPeerClient::onUdpProbeRetryTick() {
    if (mode_ != LockstepNetMode::Hybrid || udpFastPathActive_ || udpSessionToken_.empty() ||
        udpProbeAttempts_ >= 3) {
        udpProbeRetryTimer_.stop();
        return;
    }
    ++udpProbeAttempts_;
    (void)sendUdpProbe();
}

void QtLockstepPeerClient::handleIncomingPacket(const Pe32LockstepPacket& packet, bool fromUdp) {
    if (packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify)) {
        if (!fromUdp && mode_ == LockstepNetMode::Hybrid &&
            packet.text.rfind("UDPTK:", 0) == 0) {
            udpSessionToken_ = packet.text.substr(6);
            if (packet.targetFrame >= 1u && packet.targetFrame <= 65535u) {
                udpHostPort_ = static_cast<std::uint16_t>(packet.targetFrame);
            }
            udpProbeAttempts_ = 1;
            (void)sendUdpProbe();
            udpProbeRetryTimer_.start(250);
            return;
        }
        if (fromUdp && mode_ == LockstepNetMode::Hybrid && packet.text == "UPONG") {
            const auto it = pendingPingsMs_.find(packet.sequence);
            if (it != pendingPingsMs_.end()) {
                const auto rtt = static_cast<std::uint32_t>(
                    std::max<qint64>(0, clientClock_.elapsed() - it->second));
                pendingPingsMs_.erase(it);
                lastRttMs_ = rtt;
                Q_EMIT rttUpdated(rtt);
            }
            if (waitingPeerMask_ != packet.targetFrame) {
                waitingPeerMask_ = packet.targetFrame;
                Q_EMIT waitingOnPeersChanged(waitingPeerMask_);
            }
            udpProbeRetryTimer_.stop();
            if (!udpFastPathActive_) {
                udpFastPathActive_ = true;
                Q_EMIT activeTransportChanged(LockstepNetMode::Udp);
            }
            return;
        }
        if (packet.text == "PONG") {
            const auto it = pendingPingsMs_.find(packet.sequence);
            if (it != pendingPingsMs_.end()) {
                const auto rtt =
                    static_cast<std::uint32_t>(std::max<qint64>(0, clientClock_.elapsed() - it->second));
                pendingPingsMs_.erase(it);
                lastRttMs_ = rtt;
                Q_EMIT rttUpdated(rtt);
            }
            if (waitingPeerMask_ != packet.targetFrame) {
                waitingPeerMask_ = packet.targetFrame;
                Q_EMIT waitingOnPeersChanged(waitingPeerMask_);
            }
            return;
        }
        if (!fromUdp && packet.text == "SPEC_OK") {
            spectatorMode_ = true;
            reconnectingMidGame_ = true;
            spectatorId_ = static_cast<std::uint8_t>(packet.targetFrame & 0xffu);
            Q_EMIT spectateAccepted(spectatorId_);
            return;
        }
        if (!fromUdp && packet.text == "SPEC_GO") {
            reconnectingMidGame_ = false;
            Q_EMIT spectateLive(packet.targetFrame);
            return;
        }
        if (!fromUdp && packet.text == "REJOIN_SLOT") {
            reconnectingMidGame_ = true;
            const auto slot = static_cast<std::uint8_t>(
                packet.targetFrame >= 1u && packet.targetFrame <= kPe32LockstepMaxPeers
                    ? packet.targetFrame
                    : client_.peerSlot());
            Q_EMIT midGameReconnectAccepted(slot);
            return;
        }
        if (!fromUdp && packet.text == "SNAP_REQ") {
            const auto targetSlot = static_cast<std::uint8_t>(packet.sequence & 0xffu);
            const bool validPlayerTarget =
                (targetSlot >= 1u && targetSlot <= kPe32LockstepMaxPeers);
            const bool validSpecTarget =
                (targetSlot >= static_cast<std::uint8_t>(kSpectatorSnapshotFlag | 1u) &&
                 targetSlot <= static_cast<std::uint8_t>(kSpectatorSnapshotFlag | kMaxSpectators));
            if (validPlayerTarget || validSpecTarget) {
                Q_EMIT snapshotRequestedForReconnect(targetSlot);
            }
            return;
        }
        if (!fromUdp && packet.text.rfind("SNAP_HDR:", 0) == 0) {
            const QStringList parts =
                QString::fromStdString(packet.text.substr(9)).split(QLatin1Char(':'));
            if (parts.size() == 5) {
                bool ok0 = false, ok1 = false, ok2 = false, ok3 = false, ok4 = false;
                const auto compBytes = static_cast<std::size_t>(parts[0].toULongLong(&ok0));
                const auto chunkCount = static_cast<std::size_t>(parts[1].toULongLong(&ok1));
                const auto rawBytes = static_cast<std::size_t>(parts[2].toULongLong(&ok2));
                const int pausedInt = parts[3].toInt(&ok3);
                const std::uint64_t expectedHash = parts[4].toULongLong(&ok4, 16);
                if (ok0 && ok1 && ok2 && ok3 && ok4 && compBytes > 0u &&
                    compBytes <= kMaxReconnectSnapshotBytes && chunkCount > 0u &&
                    chunkCount <= 8192u) {
                    incomingSnapshot_ = IncomingSnapshotBuffer{};
                    incomingSnapshot_.active = true;
                    incomingSnapshot_.snapshotFrame = packet.targetFrame;
                    incomingSnapshot_.totalCompressedBytes = compBytes;
                    incomingSnapshot_.totalChunks = chunkCount;
                    incomingSnapshot_.rawBytes = rawBytes;
                    incomingSnapshot_.paused = (pausedInt != 0);
                    incomingSnapshot_.expectedHash = expectedHash;
                    incomingSnapshot_.chunks.resize(chunkCount);
                }
            }
            return;
        }
        if (!fromUdp && packet.text.rfind("SNPC:", 0) == 0) {
            if (!incomingSnapshot_.active) {
                return;
            }
            const std::size_t chunkIdx = static_cast<std::size_t>(packet.sequence & 0x00ffffffu);
            if (chunkIdx >= incomingSnapshot_.totalChunks) {
                return;
            }
            if (incomingSnapshot_.chunks[chunkIdx].isEmpty()) {
                ++incomingSnapshot_.receivedChunks;
            }
            incomingSnapshot_.chunks[chunkIdx] = QByteArray(
                packet.text.data() + 5, static_cast<qsizetype>(packet.text.size() - 5u));
            if (incomingSnapshot_.receivedChunks == incomingSnapshot_.totalChunks) {
                QByteArray compressed;
                compressed.reserve(static_cast<qsizetype>(incomingSnapshot_.totalCompressedBytes));
                for (const auto& ch : incomingSnapshot_.chunks) {
                    compressed.append(ch);
                }
                const std::uint32_t snapFrame = incomingSnapshot_.snapshotFrame;
                const std::size_t expectedComp = incomingSnapshot_.totalCompressedBytes;
                const std::size_t expectedRaw = incomingSnapshot_.rawBytes;
                const bool snapPaused = incomingSnapshot_.paused;
                const std::uint64_t expectedHash = incomingSnapshot_.expectedHash;
                incomingSnapshot_ = IncomingSnapshotBuffer{};

                if (static_cast<std::size_t>(compressed.size()) != expectedComp ||
                    fnv1a64Bytes(compressed.constData(), expectedComp) != expectedHash) {
                    Q_EMIT errorOccurred(
                        QStringLiteral("Reconnect snapshot checksum or size mismatch"));
                    return;
                }
                const QByteArray raw = qUncompress(compressed);
                if (static_cast<std::size_t>(raw.size()) != expectedRaw) {
                    Q_EMIT errorOccurred(
                        QStringLiteral("Reconnect snapshot decompression failed"));
                    return;
                }
                pendingReconnectSnapshot_ = PendingReconnectSnapshot{snapFrame, raw, snapPaused};
                Q_EMIT reconnectSnapshotReceived(snapFrame, raw, snapPaused);
            }
            return;
        }
        if (!fromUdp && packet.text == "REJOIN_GO") {
            reconnectingMidGame_ = false;
            client_.setRejoinCommitFrame(packet.targetFrame);
            Q_EMIT reconnectCompleted(packet.targetFrame);
            return;
        }
        if (packet.text == "WAIT") {
            if (waitingPeerMask_ != packet.targetFrame) {
                waitingPeerMask_ = packet.targetFrame;
                Q_EMIT waitingOnPeersChanged(waitingPeerMask_);
            }
            return;
        }
    }
    const bool wasStarted = client_.sessionStarted();
    if (!client_.ingestHostPacket(packet)) {
        return;
    }
    if (packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionSetup) &&
        packet.targetFrame >= 1u && packet.targetFrame <= kPe32LockstepMaxPeers &&
        !client_.sessionStarted()) {
        const auto assigned = static_cast<std::uint8_t>(packet.targetFrame);
        if (client_.peerSlot() != assigned && client_.setPeerSlot(assigned)) {
            Q_EMIT slotAssigned(assigned);
            if (heartbeatIntervalMs_ > 0u) {
                (void)sendPing();
            }
        }
    }
    if (!wasStarted && client_.sessionStarted()) {
        Q_EMIT sessionStarted();
    }
    if (packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientSessionControl)) {
        Q_EMIT sessionControlReceived(QString::fromStdString(packet.text));
    } else if (packet.opcode ==
               static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientHostDisconnect)) {
        for (const auto& ev : packet.events) {
            if (ev.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::PlayerDrop)) {
                Q_EMIT peerDropped(ev.peerSlot);
            }
        }
    } else if (packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame)) {
        if (waitingPeerMask_ != 0u) {
            waitingPeerMask_ = 0u;
            Q_EMIT waitingOnPeersChanged(0u);
        }
        if (watchedFrame_.has_value() && *watchedFrame_ == packet.targetFrame) {
            stopStallResendWatcher();
        }
        Q_EMIT frameBuffered(packet.targetFrame);
    }
    if (client_.chatLog().size() > lastChatCount_) {
        for (std::size_t i = lastChatCount_; i < client_.chatLog().size(); ++i) {
            Q_EMIT chatReceived(QString::fromStdString(client_.chatLog()[i]));
        }
        lastChatCount_ = client_.chatLog().size();
    }
}

} // namespace mnm::net
