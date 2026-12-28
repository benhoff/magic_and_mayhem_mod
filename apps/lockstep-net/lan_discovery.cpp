#include "lan_discovery.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkDatagram>

#include <algorithm>

namespace mnm::net {

namespace {
constexpr const char* kDiscoveryPrefix = "MNMDISC1:";
constexpr std::size_t kDiscoveryPrefixLen = 9u;
constexpr qsizetype kMaxDiscoveryDatagramBytes = 512;

QHostAddress normalizeSenderIpv4(const QHostAddress& raw) {
    bool ok = false;
    const quint32 ipv4 = raw.toIPv4Address(&ok);
    if (ok) {
        return QHostAddress(ipv4);
    }
    return raw;
}
} // namespace

QString LanDiscoveredGame::displayLabel() const {
    const QString tag = dedicated ? QStringLiteral(" [Dedicated]") : QString{};
    const QString tlsTag = tlsRequired ? QStringLiteral(" [TLS]") : QString{};
    const QString lockTag = passwordRequired ? QStringLiteral(" [Locked]") : QString{};
    const QString sp1Tag = sp1Balance ? QStringLiteral(" [SP1]") : QString{};
    const QString statusTag =
        inProgress
            ? (rejoinableSlots > 0 && spectatable
                   ? QStringLiteral(" [In Progress • Rejoin / Spectate]")
                   : (rejoinableSlots > 0
                          ? QStringLiteral(" [In Progress • Rejoin]")
                          : (spectatable ? QStringLiteral(" [In Progress • Spectate]")
                                         : QStringLiteral(" [In Progress]"))))
            : QString{};
    const QString mapPart =
        mapName.isEmpty() ? QStringLiteral("Arena") : mapName;
    const QString hostStr = hostAddress.isNull() ? QStringLiteral("127.0.0.1")
                                                 : hostAddress.toString();
    return QStringLiteral("%1%2%3%4%5%6 — %7 (%8/%9) @ %10:%11")
        .arg(gameName.isEmpty() ? QStringLiteral("Native Arena") : gameName, tag, tlsTag, lockTag,
             sp1Tag, statusTag, mapPart)
        .arg(currentPlayers)
        .arg(maxPlayers)
        .arg(hostStr)
        .arg(port);
}

// ---------------------------------------------------------------------------
// QtLanDiscoveryBroadcaster
// ---------------------------------------------------------------------------

QtLanDiscoveryBroadcaster::QtLanDiscoveryBroadcaster(QObject* parent) : QObject(parent) {
    connect(&beaconTimer_, &QTimer::timeout, this,
            &QtLanDiscoveryBroadcaster::onBeaconTimerTick);
}

QtLanDiscoveryBroadcaster::~QtLanDiscoveryBroadcaster() {
    stop();
}

void QtLanDiscoveryBroadcaster::setBeaconInfo(LanDiscoveredGame info) {
    info_ = std::move(info);
    if (active_) {
        sendBeaconNow(QHostAddress::Broadcast, discoveryPort_);
        sendBeaconNow(QHostAddress::LocalHost, discoveryPort_);
    }
}

void QtLanDiscoveryBroadcaster::setBeaconIntervalMs(std::uint32_t intervalMs) {
    beaconIntervalMs_ = std::max<std::uint32_t>(100u, intervalMs);
    if (active_) {
        beaconTimer_.start(static_cast<int>(beaconIntervalMs_));
    }
}

bool QtLanDiscoveryBroadcaster::start(std::uint16_t discoveryPort, QString* error) {
    stop();
    discoveryPort_ = discoveryPort;
    socket_ = std::make_unique<QUdpSocket>(this);
    connect(socket_.get(), &QUdpSocket::readyRead, this,
            &QtLanDiscoveryBroadcaster::onReadyRead);
    if (!socket_->bind(QHostAddress::AnyIPv4, discoveryPort_,
                       QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        if (error) {
            *error = socket_->errorString();
        }
        socket_.reset();
        return false;
    }
    active_ = true;
    beaconTimer_.start(static_cast<int>(beaconIntervalMs_));
    sendBeaconNow(QHostAddress::Broadcast, discoveryPort_);
    sendBeaconNow(QHostAddress::LocalHost, discoveryPort_);
    return true;
}

void QtLanDiscoveryBroadcaster::stop() {
    active_ = false;
    beaconTimer_.stop();
    if (socket_) {
        socket_->close();
        socket_.reset();
    }
}

QByteArray QtLanDiscoveryBroadcaster::encodeBeaconDatagram() const {
    QJsonObject obj;
    obj.insert(QStringLiteral("k"), QStringLiteral("beacon"));
    obj.insert(QStringLiteral("id"), info_.id);
    obj.insert(QStringLiteral("g"), info_.gameName);
    obj.insert(QStringLiteral("m"), info_.mapName);
    obj.insert(QStringLiteral("p"), int(info_.port));
    obj.insert(QStringLiteral("cur"), info_.currentPlayers);
    obj.insert(QStringLiteral("max"), info_.maxPlayers);
    obj.insert(QStringLiteral("pv"), info_.protocolVersion);
    obj.insert(QStringLiteral("sp1"), info_.sp1Balance);
    obj.insert(QStringLiteral("ded"), info_.dedicated);
    if (info_.passwordRequired) {
        obj.insert(QStringLiteral("pw"), true);
    }
    if (info_.tlsRequired) {
        obj.insert(QStringLiteral("tls"), true);
    }
    if (info_.inProgress) {
        obj.insert(QStringLiteral("ip"), true);
        obj.insert(QStringLiteral("rj"), info_.rejoinableSlots);
        if (info_.spectatable) {
            obj.insert(QStringLiteral("sp"), true);
        }
    }
    QByteArray out(kDiscoveryPrefix, static_cast<qsizetype>(kDiscoveryPrefixLen));
    out.append(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    return out;
}

void QtLanDiscoveryBroadcaster::sendBeaconNow(const QHostAddress& target,
                                              std::uint16_t targetPort) {
    if (!active_ || !socket_) {
        return;
    }
    const QByteArray payload = encodeBeaconDatagram();
    if (payload.size() > kMaxDiscoveryDatagramBytes) {
        return;
    }
    const std::uint16_t port = (targetPort != 0u) ? targetPort : discoveryPort_;
    (void)socket_->writeDatagram(payload, target, port);
}

void QtLanDiscoveryBroadcaster::onReadyRead() {
    while (socket_ && socket_->hasPendingDatagrams()) {
        const QNetworkDatagram dg = socket_->receiveDatagram(kMaxDiscoveryDatagramBytes);
        if (!dg.isValid()) {
            continue;
        }
        const QByteArray raw = dg.data();
        if (raw.size() <= static_cast<qsizetype>(kDiscoveryPrefixLen) ||
            !raw.startsWith(kDiscoveryPrefix)) {
            continue;
        }
        const QJsonDocument doc =
            QJsonDocument::fromJson(raw.mid(static_cast<qsizetype>(kDiscoveryPrefixLen)));
        if (!doc.isObject()) {
            continue;
        }
        const QString kind = doc.object().value(QStringLiteral("k")).toString();
        if (kind == QStringLiteral("probe")) {
            sendBeaconNow(normalizeSenderIpv4(dg.senderAddress()),
                          static_cast<std::uint16_t>(dg.senderPort()));
        }
    }
}

void QtLanDiscoveryBroadcaster::onBeaconTimerTick() {
    if (!active_) {
        return;
    }
    sendBeaconNow(QHostAddress::Broadcast, discoveryPort_);
    sendBeaconNow(QHostAddress::LocalHost, discoveryPort_);
}

// ---------------------------------------------------------------------------
// QtLanDiscoveryBrowser
// ---------------------------------------------------------------------------

QtLanDiscoveryBrowser::QtLanDiscoveryBrowser(QObject* parent) : QObject(parent) {
    clock_.start();
    connect(&probeTimer_, &QTimer::timeout, this, &QtLanDiscoveryBrowser::onProbeTimerTick);
    connect(&pruneTimer_, &QTimer::timeout, this, &QtLanDiscoveryBrowser::onPruneTimerTick);
}

QtLanDiscoveryBrowser::~QtLanDiscoveryBrowser() {
    stop();
}

void QtLanDiscoveryBrowser::setExpiryMs(std::uint32_t expiryMs) {
    expiryMs_ = std::max<std::uint32_t>(100u, expiryMs);
    if (active_) {
        const auto probeMs = std::clamp<std::uint32_t>(expiryMs_ / 3u, 50u, 1000u);
        probeTimer_.start(static_cast<int>(probeMs));
        pruneTimer_.start(static_cast<int>(probeMs));
    }
}

bool QtLanDiscoveryBrowser::start(std::uint16_t discoveryPort, QString* error) {
    stop();
    discoveryPort_ = discoveryPort;
    clock_.restart();
    gamesById_.clear();
    socket_ = std::make_unique<QUdpSocket>(this);
    connect(socket_.get(), &QUdpSocket::readyRead, this, &QtLanDiscoveryBrowser::onReadyRead);
    // Bind to an ephemeral port so a browser running on the same host as a broadcaster
    // never contends with the broadcaster on discoveryPort (SO_REUSEPORT unicast split).
    if (!socket_->bind(QHostAddress::AnyIPv4, 0)) {
        if (error) {
            *error = socket_->errorString();
        }
        socket_.reset();
        return false;
    }
    active_ = true;
    const auto probeMs = std::clamp<std::uint32_t>(expiryMs_ / 3u, 50u, 1000u);
    probeTimer_.start(static_cast<int>(probeMs));
    pruneTimer_.start(static_cast<int>(probeMs));
    sendProbeNow();
    return true;
}

void QtLanDiscoveryBrowser::stop() {
    active_ = false;
    probeTimer_.stop();
    pruneTimer_.stop();
    gamesById_.clear();
    if (socket_) {
        socket_->close();
        socket_.reset();
    }
}

void QtLanDiscoveryBrowser::sendProbeNow() {
    if (!active_ || !socket_) {
        return;
    }
    const QByteArray payload = QByteArrayLiteral("MNMDISC1:{\"k\":\"probe\"}");
    (void)socket_->writeDatagram(payload, QHostAddress::Broadcast, discoveryPort_);
    (void)socket_->writeDatagram(payload, QHostAddress::LocalHost, discoveryPort_);
}

QVector<LanDiscoveredGame> QtLanDiscoveryBrowser::games() const {
    QVector<LanDiscoveredGame> out;
    out.reserve(static_cast<qsizetype>(gamesById_.size()));
    for (const auto& [_, game] : gamesById_) {
        out.push_back(game);
    }
    return out;
}

void QtLanDiscoveryBrowser::onReadyRead() {
    bool changed = false;
    while (socket_ && socket_->hasPendingDatagrams()) {
        const QNetworkDatagram dg = socket_->receiveDatagram(kMaxDiscoveryDatagramBytes);
        if (!dg.isValid()) {
            continue;
        }
        const QByteArray raw = dg.data();
        if (raw.size() <= static_cast<qsizetype>(kDiscoveryPrefixLen) ||
            !raw.startsWith(kDiscoveryPrefix)) {
            continue;
        }
        const QJsonDocument doc =
            QJsonDocument::fromJson(raw.mid(static_cast<qsizetype>(kDiscoveryPrefixLen)));
        if (!doc.isObject()) {
            continue;
        }
        const QJsonObject obj = doc.object();
        if (obj.value(QStringLiteral("k")).toString() != QStringLiteral("beacon")) {
            continue;
        }
        const int portVal = obj.value(QStringLiteral("p")).toInt(0);
        if (portVal < 1 || portVal > 65535) {
            continue;
        }
        const QHostAddress senderAddr = normalizeSenderIpv4(dg.senderAddress());
        QString id = obj.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty()) {
            id = QStringLiteral("%1:%2").arg(senderAddr.toString()).arg(portVal);
        }
        LanDiscoveredGame g;
        g.id = id;
        g.hostAddress = senderAddr;
        g.port = static_cast<std::uint16_t>(portVal);
        g.gameName = obj.value(QStringLiteral("g")).toString(QStringLiteral("Native Arena"));
        g.mapName = obj.value(QStringLiteral("m")).toString();
        g.currentPlayers = std::clamp(obj.value(QStringLiteral("cur")).toInt(1), 0, 8);
        g.maxPlayers = std::clamp(obj.value(QStringLiteral("max")).toInt(4), 2, 8);
        g.protocolVersion = obj.value(QStringLiteral("pv")).toInt(3);
        g.sp1Balance = obj.value(QStringLiteral("sp1")).toBool(false);
        g.dedicated = obj.value(QStringLiteral("ded")).toBool(false);
        g.passwordRequired = obj.value(QStringLiteral("pw")).toBool(false);
        g.tlsRequired = obj.value(QStringLiteral("tls")).toBool(false);
        g.inProgress = obj.value(QStringLiteral("ip")).toBool(false);
        g.spectatable = obj.value(QStringLiteral("sp")).toBool(false);
        g.rejoinableSlots = std::clamp(obj.value(QStringLiteral("rj")).toInt(0), 0, 8);
        g.lastSeenMs = clock_.elapsed();

        const auto it = gamesById_.find(id);
        if (it == gamesById_.end()) {
            gamesById_.emplace(id, std::move(g));
            changed = true;
        } else {
            const auto& prev = it->second;
            const bool metaChanged =
                (prev.hostAddress != g.hostAddress || prev.port != g.port ||
                 prev.gameName != g.gameName || prev.mapName != g.mapName ||
                 prev.currentPlayers != g.currentPlayers || prev.maxPlayers != g.maxPlayers ||
                 prev.sp1Balance != g.sp1Balance || prev.dedicated != g.dedicated ||
                 prev.passwordRequired != g.passwordRequired ||
                 prev.tlsRequired != g.tlsRequired ||
                 prev.inProgress != g.inProgress || prev.spectatable != g.spectatable ||
                 prev.rejoinableSlots != g.rejoinableSlots);
            it->second = std::move(g);
            if (metaChanged) {
                changed = true;
            }
        }
    }
    if (changed) {
        emitGamesIfChanged(true);
    }
}

void QtLanDiscoveryBrowser::onProbeTimerTick() {
    sendProbeNow();
}

void QtLanDiscoveryBrowser::onPruneTimerTick() {
    if (!active_) {
        return;
    }
    const qint64 now = clock_.elapsed();
    bool removed = false;
    for (auto it = gamesById_.begin(); it != gamesById_.end();) {
        if ((now - it->second.lastSeenMs) >= static_cast<qint64>(expiryMs_)) {
            it = gamesById_.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    if (removed) {
        emitGamesIfChanged(true);
    }
}

void QtLanDiscoveryBrowser::emitGamesIfChanged(bool force) {
    if (force) {
        Q_EMIT gamesChanged(games());
    }
}

} // namespace mnm::net
