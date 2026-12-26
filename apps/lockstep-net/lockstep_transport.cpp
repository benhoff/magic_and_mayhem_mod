#include "lockstep_transport.hpp"

#include <QNetworkDatagram>
#include <QPointer>

#include <algorithm>
#include <cstring>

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

// ---------------------------------------------------------------------------
// QtLockstepHostServer
// ---------------------------------------------------------------------------

QtLockstepHostServer::QtLockstepHostServer(LockstepNetMode mode, QObject* parent)
    : QObject(parent), mode_(mode) {}

QtLockstepHostServer::~QtLockstepHostServer() {
    stop();
}

bool QtLockstepHostServer::expectPeerSlot(std::uint8_t peerSlot, std::string name) {
    return host_.registerPeer(peerSlot, std::move(name));
}

void QtLockstepHostServer::setFaultConfig(const LockstepHostFaultConfig& faults) {
    faults_ = faults;
    faultAlreadyDropped_ = false;
    droppedScheduledKeys_.clear();
}

bool QtLockstepHostServer::startListening(const QHostAddress& address,
                                          std::uint16_t port,
                                          std::string* error) {
    stop();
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
    return true;
}

void QtLockstepHostServer::stop() {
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
    tcpPeers_.clear();
    udpPeers_.clear();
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

void QtLockstepHostServer::onUdpReadyRead() {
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
        const UdpEndpoint ep{dg.senderAddress(), static_cast<std::uint16_t>(dg.senderPort())};
        handleIncomingPacket(pkt, ep, nullptr);
    }
}

void QtLockstepHostServer::onTcpNewConnection() {
    while (tcpServer_ && tcpServer_->hasPendingConnections()) {
        QTcpSocket* sock = tcpServer_->nextPendingConnection();
        if (!sock) {
            continue;
        }
        sock->setSocketOption(QAbstractSocket::LowDelayOption, 1);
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
    it->second.append(sock->readAll());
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
    tcpRxBuffers_.erase(sock);
    sock->deleteLater();

    // Synthesize HostClientDisconnect for any abruptly dropped TCP peer still active
    // in Pe32LockstepHost so surviving peers receive PlayerDrop and flush pending turns.
    for (std::uint8_t slot : departedSlots) {
        if (!host_.isPeerConnected(slot)) {
            continue;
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
        Q_EMIT peerDisconnected(slot);
    }
}

void QtLockstepHostServer::handleIncomingPacket(const Pe32LockstepPacket& packet,
                                                const std::optional<UdpEndpoint>& udpFrom,
                                                QTcpSocket* tcpFrom) {
    const bool isDisconnect =
        (packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::HostClientDisconnect));
    if (!isDisconnect && packet.senderSlot >= 1u && packet.senderSlot <= kPe32LockstepMaxPeers) {
        if (udpFrom.has_value()) {
            const bool isNew = (udpPeers_.find(packet.senderSlot) == udpPeers_.end());
            udpPeers_[packet.senderSlot] = *udpFrom;
            if (isNew) {
                Q_EMIT peerEndpointBound(packet.senderSlot);
            }
        } else if (tcpFrom != nullptr) {
            const bool isNew = (tcpPeers_.find(packet.senderSlot) == tcpPeers_.end());
            tcpPeers_[packet.senderSlot] = tcpFrom;
            if (isNew) {
                Q_EMIT peerEndpointBound(packet.senderSlot);
            }
        }
    }

    const bool wasStarted = host_.sessionStarted();
    std::vector<Pe32LockstepPacket> outPackets;
    if (!host_.ingestClientPacket(packet, outPackets)) {
        return;
    }

    if (isDisconnect) {
        udpPeers_.erase(packet.senderSlot);
        tcpPeers_.erase(packet.senderSlot);
    }

    const bool isResend =
        (packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::HostResendRequest));
    for (const auto& out : outPackets) {
        if (isResend) {
            sendPacketToPeer(packet.senderSlot, out, /*isResendReply=*/true);
            Q_EMIT resendReplySent(packet.senderSlot, out.targetFrame);
        } else {
            broadcastPacket(out);
            if (out.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame)) {
                Q_EMIT authoritativeFrameBroadcast(out.targetFrame);
            }
        }
    }

    if (isDisconnect) {
        Q_EMIT peerDisconnected(packet.senderSlot);
    }

    if (packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionSetup)) {
        Q_EMIT peerSessionSetup(packet.senderSlot, QString::fromStdString(packet.text));
    } else if (packet.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::HostLobbyReady)) {
        QString peerName;
        for (const auto& out : outPackets) {
            if (out.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientLobbyState)) {
                peerName = QString::fromStdString(out.text);
                break;
            }
        }
        Q_EMIT peerLobbyReady(packet.senderSlot, peerName);
    }

    if (!wasStarted && host_.sessionStarted()) {
        Q_EMIT sessionStarted();
    }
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
        if (!udpSocket_ || it == udpPeers_.end()) {
            return false;
        }
        std::vector<std::uint8_t> bytes;
        std::string err;
        if (!encodeLockstepPacket(packet, bytes, &err)) {
            Q_EMIT errorOccurred(QString::fromStdString(err));
            return false;
        }
        const qint64 written = udpSocket_->writeDatagram(
            reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()),
            it->second.address, it->second.port);
        if (written != static_cast<qint64>(bytes.size())) {
            Q_EMIT errorOccurred(udpSocket_->errorString());
            return false;
        }
        ++stats_.txPackets;
        return true;
    }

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
    const qint64 written = sock->write(framed);
    if (sock && sock->state() == QAbstractSocket::ConnectedState) {
        sock->flush();
    }
    if (written != framed.size()) {
        Q_EMIT errorOccurred(sock ? sock->errorString() : QStringLiteral("TCP socket closed"));
        return false;
    }
    ++stats_.txPackets;
    return true;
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
    connect(&resendTimer_, &QTimer::timeout, this, &QtLockstepPeerClient::onResendTimerTick);
}

QtLockstepPeerClient::~QtLockstepPeerClient() {
    disconnectFromHost();
}

bool QtLockstepPeerClient::connectToHost(const QHostAddress& hostAddress,
                                         std::uint16_t hostPort,
                                         std::string* error) {
    disconnectFromHost();
    hostAddress_ = hostAddress;
    hostPort_ = hostPort;

    if (mode_ == LockstepNetMode::Udp) {
        udpSocket_ = std::make_unique<QUdpSocket>(this);
        connect(udpSocket_.get(), &QUdpSocket::readyRead, this,
                &QtLockstepPeerClient::onUdpReadyRead);
        if (!udpSocket_->bind(QHostAddress::LocalHost, 0)) {
            const QString errStr = udpSocket_->errorString();
            if (error) {
                *error = errStr.toStdString();
            }
            Q_EMIT errorOccurred(errStr);
            udpSocket_.reset();
            return false;
        }
        udpConnected_ = true;
        Q_EMIT connected();
        return true;
    }

    tcpSocket_ = std::make_unique<QTcpSocket>(this);
    tcpSocket_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    connect(tcpSocket_.get(), &QTcpSocket::connected, this,
            &QtLockstepPeerClient::onTcpConnected);
    connect(tcpSocket_.get(), &QTcpSocket::disconnected, this,
            &QtLockstepPeerClient::onTcpDisconnected);
    connect(tcpSocket_.get(), &QTcpSocket::readyRead, this,
            &QtLockstepPeerClient::onTcpReadyRead);
    connect(tcpSocket_.get(), &QTcpSocket::errorOccurred, this,
            &QtLockstepPeerClient::onTcpErrorOccurred);
    tcpSocket_->connectToHost(hostAddress, hostPort);
    return true;
}

void QtLockstepPeerClient::disconnectFromHost() {
    stopStallResendWatcher();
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

bool QtLockstepPeerClient::sendFramePacket(std::uint32_t currentFrame,
                                           std::uint32_t localPrngWord) {
    const Pe32LockstepPacket pkt = client_.buildClientFramePacket(currentFrame, localPrngWord);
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

bool QtLockstepPeerClient::pollAndSendResendIfStalled(std::uint32_t currentFrame,
                                                      std::uint32_t elapsedStallMs) {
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

bool QtLockstepPeerClient::sendPacket(const Pe32LockstepPacket& packet) {
    if (mode_ == LockstepNetMode::Udp) {
        if (!udpSocket_ || !udpConnected_) {
            return false;
        }
        std::vector<std::uint8_t> bytes;
        std::string err;
        if (!encodeLockstepPacket(packet, bytes, &err)) {
            Q_EMIT errorOccurred(QString::fromStdString(err));
            return false;
        }
        const qint64 written = udpSocket_->writeDatagram(
            reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()),
            hostAddress_, hostPort_);
        if (written != static_cast<qint64>(bytes.size())) {
            Q_EMIT errorOccurred(udpSocket_->errorString());
            return false;
        }
        ++stats_.txPackets;
        return true;
    }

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
    return true;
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
        handleIncomingPacket(pkt);
    }
}

void QtLockstepPeerClient::onTcpConnected() {
    Q_EMIT connected();
}

void QtLockstepPeerClient::onTcpDisconnected() {
    stopStallResendWatcher();
    Q_EMIT disconnected();
}

void QtLockstepPeerClient::onTcpReadyRead() {
    if (!tcpSocket_) {
        return;
    }
    tcpRxBuffer_.append(tcpSocket_->readAll());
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
        handleIncomingPacket(pkt);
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

void QtLockstepPeerClient::handleIncomingPacket(const Pe32LockstepPacket& packet) {
    const bool wasStarted = client_.sessionStarted();
    if (!client_.ingestHostPacket(packet)) {
        return;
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
