#include "lockstep_transport.hpp"

#include <QNetworkDatagram>
#include <QPointer>
#include <QRandomGenerator>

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

void QtLockstepHostServer::resetForNewMatch() {
    host_.resetForNewMatch();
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

    tcpServer_ = std::make_unique<QTcpServer>(this);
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
    udpPeers_.clear();
    peerLastSeenMs_.clear();
    peerRttMs_.clear();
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
    pkt.targetFrame = tcpServer_->serverPort();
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

        if (mode_ == LockstepNetMode::Hybrid) {
            // Hybrid UDP only accepts:
            //  1) Authenticated UPING:<token> probes (to establish/keep-alive UDP fast-path)
            //  2) LockstepFrame (1) & HostResendRequest (19) from an already-authenticated endpoint
            if (pkt.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify) &&
                pkt.text.rfind("UPING:", 0) == 0) {
                const std::string token = pkt.text.substr(6);
                const auto tokIt = peerUdpTokens_.find(pkt.senderSlot);
                if (pkt.senderSlot < 1u || pkt.senderSlot > kPe32LockstepMaxPeers ||
                    tcpPeers_.find(pkt.senderSlot) == tcpPeers_.end() ||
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
    auto it = tcpRxBuffers_.find(sock.data());
    if (it == tcpRxBuffers_.end()) {
        return;
    }
    const QByteArray incoming = sock->readAll();
    if (static_cast<std::size_t>(it->second.size() + incoming.size()) > kMaxTcpRxBufferBytes) {
        ++stats_.rejectedPackets;
        Q_EMIT packetRejected(QStringLiteral("TCP receive buffer exceeded 16 KiB limit"));
        sock->disconnectFromHost();
        return;
    }
    it->second.append(incoming);
    for (;;) {
        if (!sock) {
            break;
        }
        auto cur = tcpRxBuffers_.find(sock.data());
        if (cur == tcpRxBuffers_.end()) {
            break;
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
            break;
        }
        ++stats_.rxPackets;
        handleIncomingPacket(pkt, std::nullopt, sock.data());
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
}

void QtLockstepHostServer::onTcpClientDisconnected() {
    auto* sock = qobject_cast<QTcpSocket*>(sender());
    if (!sock) {
        return;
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

bool QtLockstepHostServer::sendTcpPacketToPeer(std::uint8_t peerSlot,
                                               const Pe32LockstepPacket& packet) {
    const auto it = tcpPeers_.find(peerSlot);
    if (it == tcpPeers_.end() || !it->second ||
        it->second->state() != QAbstractSocket::ConnectedState) {
        return false;
    }
    QPointer<QTcpSocket> sock = it->second;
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
            std::max<qint64>(now + static_cast<qint64>(delayMs), wanTcpNextDeliverMs_[peerSlot]);
        wanTcpNextDeliverMs_[peerSlot] = deliverAt;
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

    tcpSocket_ = std::make_unique<QTcpSocket>(this);
    tcpSocket_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    tcpSocket_->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
    connect(tcpSocket_.get(), &QTcpSocket::connected, this,
            &QtLockstepPeerClient::onTcpConnected);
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
    tcpSocket_->connectToHost(hostAddress, hostPort);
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
    return tcpSocket_ && tcpSocket_->state() == QAbstractSocket::ConnectedState;
}

bool QtLockstepPeerClient::sendSessionSetup(std::string_view peerName) {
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

void QtLockstepPeerClient::resetForNewMatch() {
    stopStallResendWatcher();
    recentSentFrames_.clear();
    waitingPeerMask_ = 0u;
    client_.resetForNewMatch();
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
    pkt.text = std::string(message);
    return sendPacket(pkt);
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
    if (!tcpSocket_) {
        return;
    }
    const QByteArray incoming = tcpSocket_->readAll();
    if (static_cast<std::size_t>(tcpRxBuffer_.size() + incoming.size()) > kMaxTcpRxBufferBytes) {
        ++stats_.rejectedPackets;
        Q_EMIT packetRejected(QStringLiteral("client TCP receive buffer exceeded 16 KiB limit"));
        tcpSocket_->disconnectFromHost();
        return;
    }
    tcpRxBuffer_.append(incoming);
    for (;;) {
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
            break;
        }
        ++stats_.rxPackets;
        handleIncomingPacket(pkt, /*fromUdp=*/false);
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
