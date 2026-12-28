#include "dedicated_server.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTcpSocket>
#include <QTimer>

#include <algorithm>

namespace mnm::net {

namespace {
constexpr qsizetype kMaxStatusHttpRequestBytes = 4096;

void parseRelayHostPort(const QString& spec, QString& outHost, std::uint16_t& outPort) {
    const QString trimmed = spec.trimmed();
    if (trimmed.isEmpty()) {
        outHost.clear();
        outPort = kDefaultRelayPort;
        return;
    }
    const int colon = trimmed.lastIndexOf(QLatin1Char(':'));
    if (colon > 0) {
        outHost = trimmed.left(colon).trimmed();
        const std::uint16_t rp = static_cast<std::uint16_t>(trimmed.mid(colon + 1).toUInt());
        outPort = (rp != 0u) ? rp : kDefaultRelayPort;
    } else {
        outHost = trimmed;
        outPort = kDefaultRelayPort;
    }
}

int defaultPortraitForSlot(int slot) {
    static constexpr int kDefaults[8] = {0, 7, 4, 9, 2, 5, 6, 11};
    return kDefaults[std::clamp(slot, 0, 7)];
}

int defaultColourForSlot(int slot) {
    static constexpr int kDefaults[8] = {2, 1, 0, 3, 4, 5, 6, 7};
    return kDefaults[std::clamp(slot, 0, 7)];
}

QJsonArray encodeLoadoutCompact(const std::optional<std::array<int, 63>>& loadout) {
    QJsonArray pairs;
    if (!loadout) {
        return pairs;
    }
    for (int idx = 0; idx < 63; ++idx) {
        const int ing = (*loadout)[static_cast<std::size_t>(idx)];
        if (ing >= 0 && ing < 21) {
            pairs.append(idx);
            pairs.append(ing);
        }
    }
    return pairs;
}

std::optional<std::array<int, 63>> decodeLoadoutCompact(const QJsonArray& pairs) {
    if (pairs.size() < 2) {
        return std::nullopt;
    }
    std::array<int, 63> table{};
    table.fill(-1);
    bool any = false;
    for (int i = 0; i + 1 < pairs.size(); i += 2) {
        const int idx = pairs[i].toInt(-1);
        const int ing = pairs[i + 1].toInt(-1);
        if (idx >= 0 && idx < 63 && ing >= 0 && ing < 21) {
            table[static_cast<std::size_t>(idx)] = ing;
            any = true;
        }
    }
    return any ? std::optional<std::array<int, 63>>(table) : std::nullopt;
}
} // namespace

bool loadDedicatedServerConfigFromJson(const QString& path,
                                       DedicatedServerConfig& cfg,
                                       QString* error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("Failed to open config '%1': %2")
                         .arg(path, file.errorString());
        }
        return false;
    }
    const QByteArray raw = file.read(1024 * 1024);
    QJsonParseError parseErr{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) {
            *error = QStringLiteral("Invalid JSON in '%1': %2")
                         .arg(path, parseErr.errorString());
        }
        return false;
    }
    const QJsonObject obj = doc.object();
    if (obj.contains(QStringLiteral("host"))) {
        const QString h = obj.value(QStringLiteral("host")).toString().trimmed();
        if (h.isEmpty() || h == QStringLiteral("0.0.0.0")) {
            cfg.bindAddress = QHostAddress::AnyIPv4;
        } else {
            QHostAddress parsed(h);
            if (!parsed.isNull()) {
                cfg.bindAddress = parsed;
            }
        }
    }
    if (obj.contains(QStringLiteral("port"))) {
        const int p = obj.value(QStringLiteral("port")).toInt(int(cfg.port));
        if (p >= 0 && p <= 65535) {
            cfg.port = static_cast<std::uint16_t>(p);
        }
    }
    if (obj.contains(QStringLiteral("name"))) {
        cfg.gameName = obj.value(QStringLiteral("name")).toString(cfg.gameName);
    }
    if (obj.contains(QStringLiteral("map_id"))) {
        cfg.mapId = obj.value(QStringLiteral("map_id")).toString(cfg.mapId);
    }
    if (obj.contains(QStringLiteral("map_name"))) {
        cfg.mapName = obj.value(QStringLiteral("map_name")).toString(cfg.mapName);
    }
    if (obj.contains(QStringLiteral("map_checksum"))) {
        cfg.mapChecksum = obj.value(QStringLiteral("map_checksum")).toString().trimmed();
    }
    if (obj.contains(QStringLiteral("max_players"))) {
        cfg.maxPlayers = static_cast<std::uint8_t>(
            std::clamp(obj.value(QStringLiteral("max_players")).toInt(int(cfg.maxPlayers)), 2, 8));
    }
    if (obj.contains(QStringLiteral("ai"))) {
        cfg.aiFillers = std::clamp(obj.value(QStringLiteral("ai")).toInt(cfg.aiFillers), 0, 7);
    }
    if (obj.contains(QStringLiteral("teams"))) {
        const QJsonValue tv = obj.value(QStringLiteral("teams"));
        if (tv.isString()) {
            const QString t = tv.toString().trimmed().toLower();
            cfg.teamMode = (t == QStringLiteral("teams") || t == QStringLiteral("2v2") ||
                            t == QStringLiteral("4v4"))
                               ? 1
                               : 0;
        } else {
            cfg.teamMode = std::clamp(tv.toInt(cfg.teamMode), 0, 1);
        }
    }
    if (obj.contains(QStringLiteral("sp1"))) {
        cfg.sp1Balance = obj.value(QStringLiteral("sp1")).toBool(cfg.sp1Balance);
    }
    if (obj.contains(QStringLiteral("seed"))) {
        const auto s = static_cast<std::uint32_t>(
            std::max<qint64>(1, obj.value(QStringLiteral("seed")).toInteger(cfg.initialSeed)));
        cfg.initialSeed = s;
    }
    if (obj.contains(QStringLiteral("discovery_port"))) {
        const int dp = obj.value(QStringLiteral("discovery_port")).toInt(int(cfg.lanDiscoveryPort));
        if (dp >= 0 && dp <= 65535) {
            cfg.lanDiscoveryPort = static_cast<std::uint16_t>(dp);
        }
    }
    if (obj.contains(QStringLiteral("inactivity_ms"))) {
        cfg.inactivityTimeoutMs = static_cast<std::uint32_t>(std::max<qint64>(
            0, obj.value(QStringLiteral("inactivity_ms")).toInteger(cfg.inactivityTimeoutMs)));
    }
    if (obj.contains(QStringLiteral("allow_spectators"))) {
        cfg.allowSpectators = obj.value(QStringLiteral("allow_spectators")).toBool(cfg.allowSpectators);
    }
    if (obj.contains(QStringLiteral("upnp"))) {
        cfg.enableUpnp = obj.value(QStringLiteral("upnp")).toBool(cfg.enableUpnp);
    }
    if (obj.contains(QStringLiteral("relay"))) {
        parseRelayHostPort(obj.value(QStringLiteral("relay")).toString(), cfg.relayHost,
                           cfg.relayPort);
    }
    if (obj.contains(QStringLiteral("relay_host"))) {
        cfg.relayHost = obj.value(QStringLiteral("relay_host")).toString().trimmed();
    }
    if (obj.contains(QStringLiteral("relay_port"))) {
        const int rp = obj.value(QStringLiteral("relay_port")).toInt(int(cfg.relayPort));
        if (rp > 0 && rp <= 65535) {
            cfg.relayPort = static_cast<std::uint16_t>(rp);
        }
    }
    if (obj.contains(QStringLiteral("room_code"))) {
        cfg.preferredRoomCode = obj.value(QStringLiteral("room_code")).toString().trimmed();
    }
    if (obj.contains(QStringLiteral("tls_cert"))) {
        cfg.tlsServer.certPath = obj.value(QStringLiteral("tls_cert")).toString().trimmed();
    }
    if (obj.contains(QStringLiteral("tls_key"))) {
        cfg.tlsServer.keyPath = obj.value(QStringLiteral("tls_key")).toString().trimmed();
    }
    if (obj.contains(QStringLiteral("tls_ca_cert"))) {
        cfg.tlsServer.caCertPath = obj.value(QStringLiteral("tls_ca_cert")).toString().trimmed();
    }
    if (!cfg.tlsServer.certPath.isEmpty() && !cfg.tlsServer.keyPath.isEmpty()) {
        cfg.tlsServer.enabled = true;
    }
    if (obj.contains(QStringLiteral("relay_tls"))) {
        cfg.relayTls.enabled = obj.value(QStringLiteral("relay_tls")).toBool(cfg.relayTls.enabled);
    }
    if (obj.contains(QStringLiteral("relay_ca_cert"))) {
        cfg.relayTls.caCertPath = obj.value(QStringLiteral("relay_ca_cert")).toString().trimmed();
    }
    if (obj.contains(QStringLiteral("relay_allow_self_signed"))) {
        cfg.relayTls.allowSelfSigned = obj.value(QStringLiteral("relay_allow_self_signed"))
                                           .toBool(cfg.relayTls.allowSelfSigned);
    }
    if (obj.contains(QStringLiteral("password"))) {
        cfg.password = obj.value(QStringLiteral("password")).toString().trimmed();
    }
    if (obj.contains(QStringLiteral("bans_file"))) {
        cfg.bansFilePath = obj.value(QStringLiteral("bans_file")).toString().trimmed();
    }
    if (obj.contains(QStringLiteral("status_port"))) {
        const int sp = obj.value(QStringLiteral("status_port")).toInt(-1);
        if (sp >= 0 && sp <= 65535) {
            cfg.statusHttpPort = static_cast<std::uint16_t>(sp);
        } else {
            cfg.statusHttpPort.reset();
        }
    }
    if (obj.contains(QStringLiteral("status_host"))) {
        const QString sh = obj.value(QStringLiteral("status_host")).toString().trimmed();
        if (sh == QStringLiteral("0.0.0.0")) {
            cfg.statusHttpBindAddress = QHostAddress::AnyIPv4;
        } else if (!sh.isEmpty()) {
            QHostAddress parsed(sh);
            if (!parsed.isNull()) {
                cfg.statusHttpBindAddress = parsed;
            }
        }
    }
    return true;
}

QtDedicatedLobbyServer::QtDedicatedLobbyServer(DedicatedServerConfig config, QObject* parent)
    : QObject(parent),
      config_(std::move(config)),
      server_(config_.netMode, this),
      lanBeacon_(this),
      natMapper_(this),
      relayBridge_(this),
      seed_(config_.initialSeed) {
    config_.maxPlayers = std::clamp<std::uint8_t>(config_.maxPlayers, 2u, 8u);
    config_.aiFillers = std::clamp(config_.aiFillers, 0, 7);
    config_.teamMode = std::clamp(config_.teamMode, 0, 2);

    connect(&server_, &QtLockstepHostServer::peerSessionSetup, this,
            &QtDedicatedLobbyServer::onPeerSessionSetup);
    connect(&server_, &QtLockstepHostServer::peerSessionControl, this,
            &QtDedicatedLobbyServer::onPeerSessionControl);
    connect(&server_, &QtLockstepHostServer::peerRttUpdated, this,
            &QtDedicatedLobbyServer::onPeerRttUpdated);
    connect(&server_, &QtLockstepHostServer::peerLobbyReady, this,
            &QtDedicatedLobbyServer::onPeerLobbyReady);
    connect(&server_, &QtLockstepHostServer::peerDisconnected, this,
            &QtDedicatedLobbyServer::onPeerDisconnected);
    connect(&server_, &QtLockstepHostServer::peerReconnecting, this,
            &QtDedicatedLobbyServer::onPeerReconnecting);
    connect(&server_, &QtLockstepHostServer::peerRejoined, this,
            &QtDedicatedLobbyServer::onPeerRejoined);
    connect(&server_, &QtLockstepHostServer::spectatorJoining, this,
            &QtDedicatedLobbyServer::onSpectatorJoining);
    connect(&server_, &QtLockstepHostServer::spectatorConnected, this,
            &QtDedicatedLobbyServer::onSpectatorConnected);
    connect(&server_, &QtLockstepHostServer::spectatorDisconnected, this,
            &QtDedicatedLobbyServer::onSpectatorDisconnected);
    connect(&server_, &QtLockstepHostServer::aboutToStartSession, this,
            &QtDedicatedLobbyServer::onAboutToStartSession);
    connect(&server_, &QtLockstepHostServer::sessionStarted, this,
            &QtDedicatedLobbyServer::onSessionStarted);

    connect(&natMapper_, &QtNatPortMapper::mappingSucceeded, this,
            [this](const NatPortMapResult& res) {
                Q_EMIT logMessage(
                    QStringLiteral("NAT port mapped (%1) — public %2:%3")
                        .arg(res.detail,
                             res.externalIp.isEmpty() ? QStringLiteral("<unknown>") : res.externalIp)
                        .arg(res.externalPort));
            });
    connect(&natMapper_, &QtNatPortMapper::mappingFailed, this,
            [this](const QString& reason) {
                Q_EMIT logMessage(QStringLiteral("UPnP/NAT-PMP unavailable: %1").arg(reason));
            });
    connect(&relayBridge_, &QtRelayHostBridge::roomCreated, this,
            [this](const QString& code) {
                Q_EMIT logMessage(
                    QStringLiteral("NAT Relay connected — Room Code: %1").arg(code));
            });
    connect(&relayBridge_, &QtRelayHostBridge::errorOccurred, this,
            [this](const QString& reason) {
                Q_EMIT logMessage(QStringLiteral("NAT Relay error: %1").arg(reason));
            });
}

QtDedicatedLobbyServer::~QtDedicatedLobbyServer() {
    stop();
}

bool QtDedicatedLobbyServer::start(std::string* error) {
    stop();
    inMatch_ = false;
    readyPeers_.clear();
    for (auto& s : slots_) {
        s = SlotState{};
    }
    syncAiFillers();

    server_.setDynamicSlotRange(1u, config_.maxPlayers);
    server_.setPeerInactivityTimeoutMs(config_.inactivityTimeoutMs);
    server_.setWanImpairment(config_.wanImpairment);
    server_.setRoomPassword(config_.password);
    server_.setTlsConfig(config_.tlsServer);
    if (!config_.bansFilePath.trimmed().isEmpty()) {
        (void)loadBansFromFile();
    }
    if (!server_.startListening(config_.bindAddress, config_.port, error)) {
        return false;
    }
    uptimeClock_.start();

    if (config_.statusHttpPort.has_value()) {
        statusHttpServer_ = std::make_unique<QTcpServer>(this);
        connect(statusHttpServer_.get(), &QTcpServer::newConnection, this,
                &QtDedicatedLobbyServer::onStatusHttpNewConnection);
        if (!statusHttpServer_->listen(config_.statusHttpBindAddress, *config_.statusHttpPort)) {
            Q_EMIT logMessage(QStringLiteral("HTTP status endpoint unavailable on %1:%2: %3")
                                  .arg(config_.statusHttpBindAddress.toString())
                                  .arg(*config_.statusHttpPort)
                                  .arg(statusHttpServer_->errorString()));
            statusHttpServer_.reset();
        } else {
            Q_EMIT logMessage(QStringLiteral("HTTP status endpoint listening on http://%1:%2/status")
                                  .arg(statusHttpServer_->serverAddress().toString())
                                  .arg(statusHttpServer_->serverPort()));
        }
    }

    if (config_.lanDiscoveryPort != 0u) {
        QString discErr;
        if (!lanBeacon_.start(config_.lanDiscoveryPort, &discErr)) {
            Q_EMIT logMessage(
                QStringLiteral("LAN discovery beacon unavailable on port %1: %2")
                    .arg(config_.lanDiscoveryPort)
                    .arg(discErr));
        } else {
            refreshLanBeacon();
        }
    }
    if (config_.enableUpnp && config_.bindAddress != QHostAddress::LocalHost) {
        natMapper_.mapTcpAndUdp(server_.listenPort(),
                                QStringLiteral("Magic & Mayhem Dedicated"));
    }
    if (!config_.relayHost.trimmed().isEmpty()) {
        QHostAddress relayAddr(config_.relayHost.trimmed());
        if (relayAddr.isNull()) {
            relayAddr = QHostAddress::LocalHost;
        }
        relayBridge_.setTlsConfig(config_.relayTls);
        (void)relayBridge_.start(relayAddr, config_.relayPort, server_.listenPort(),
                                 config_.preferredRoomCode);
    }
    Q_EMIT logMessage(
        QStringLiteral("Dedicated server '%1' listening on %2:%3 (TLS=%4, UDP fast-path=%5, max=%6)")
            .arg(config_.gameName, server_.listenAddress().toString())
            .arg(server_.listenPort())
            .arg(server_.isTlsEnabled() ? QStringLiteral("on") : QStringLiteral("off"),
                 server_.isHybridUdpListening() ? QStringLiteral("on") : QStringLiteral("off"))
            .arg(config_.maxPlayers));
    return true;
}

void QtDedicatedLobbyServer::stop() {
    if (statusHttpServer_) {
        statusHttpServer_->close();
        statusHttpServer_.reset();
    }
    for (auto& [sock, _] : statusHttpBuffers_) {
        if (sock) {
            sock->disconnect(this);
            sock->close();
            sock->deleteLater();
        }
    }
    statusHttpBuffers_.clear();
    relayBridge_.stop();
    natMapper_.unmapAll();
    lanBeacon_.stop();
    server_.stop();
    inMatch_ = false;
    readyPeers_.clear();
    for (auto& s : slots_) {
        s = SlotState{};
    }
}

std::uint16_t QtDedicatedLobbyServer::statusHttpPort() const {
    return (statusHttpServer_ && statusHttpServer_->isListening()) ? statusHttpServer_->serverPort()
                                                                   : 0u;
}

bool QtDedicatedLobbyServer::loadBansFromFile() {
    const QString path = config_.bansFilePath.trimmed();
    if (path.isEmpty()) {
        return false;
    }
    QFile file(path);
    if (!file.exists()) {
        return true;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        Q_EMIT logMessage(
            QStringLiteral("Failed to read bans file '%1': %2").arg(path, file.errorString()));
        return false;
    }
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.read(512 * 1024), &err);
    if (err.error != QJsonParseError::NoError) {
        Q_EMIT logMessage(
            QStringLiteral("Invalid JSON in bans file '%1': %2").arg(path, err.errorString()));
        return false;
    }
    QJsonArray ips;
    if (doc.isArray()) {
        ips = doc.array();
    } else if (doc.isObject()) {
        ips = doc.object().value(QStringLiteral("banned_ips")).toArray();
    }
    int loaded = 0;
    for (const QJsonValue& v : ips) {
        const QHostAddress addr(v.toString().trimmed());
        if (!addr.isNull() && server_.banAddress(addr)) {
            ++loaded;
        }
    }
    if (loaded > 0) {
        Q_EMIT logMessage(QStringLiteral("Loaded %1 banned IP(s) from %2").arg(loaded).arg(path));
    }
    return true;
}

bool QtDedicatedLobbyServer::saveBansToFile() const {
    const QString path = config_.bansFilePath.trimmed();
    if (path.isEmpty()) {
        return true;
    }
    const QFileInfo fi(path);
    if (!fi.dir().exists()) {
        (void)QDir().mkpath(fi.dir().absolutePath());
    }
    QJsonArray ips;
    for (const QString& ip : server_.bannedAddresses()) {
        ips.append(ip);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("banned_ips"), ips);

    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return out.commit();
}

QJsonObject QtDedicatedLobbyServer::buildStatusJson() const {
    QJsonObject obj;
    obj.insert(QStringLiteral("name"), config_.gameName);
    obj.insert(QStringLiteral("state"),
               inMatch_ ? QStringLiteral("in_match") : QStringLiteral("lobby"));
    obj.insert(QStringLiteral("port"), int(listenPort()));
    obj.insert(QStringLiteral("tls_enabled"), server_.isTlsEnabled());
    obj.insert(QStringLiteral("udp_fast_path"), isHybridUdpListening());
    obj.insert(QStringLiteral("protocol_version"), kDedicatedLobbyProtocolVersion);
    obj.insert(QStringLiteral("map_id"), config_.mapId);
    obj.insert(QStringLiteral("map_name"), config_.mapName);
    obj.insert(QStringLiteral("seed"), qint64(seed_));
    obj.insert(QStringLiteral("teams"),
               config_.teamMode == 1 ? QStringLiteral("teams") : QStringLiteral("ffa"));
    obj.insert(QStringLiteral("sp1_balance"), config_.sp1Balance);
    obj.insert(QStringLiteral("password_required"), server_.isPasswordRequired());
    obj.insert(QStringLiteral("spectators_allowed"), config_.allowSpectators);
    obj.insert(QStringLiteral("spectator_chat_muted"), server_.isSpectatorChatMuted());
    obj.insert(QStringLiteral("max_players"), int(config_.maxPlayers));
    obj.insert(QStringLiteral("human_players"), connectedHumanCount());
    obj.insert(QStringLiteral("ai_fillers"), config_.aiFillers);
    obj.insert(QStringLiteral("spectator_count"), spectatorCount());
    obj.insert(QStringLiteral("matches_started"), qint64(matchesStarted_));
    obj.insert(QStringLiteral("uptime_s"),
               uptimeClock_.isValid() ? qint64(uptimeClock_.elapsed() / 1000) : qint64(0));
    obj.insert(QStringLiteral("relay_room_code"), relayBridge_.roomCode());

    QJsonArray playersArr;
    for (int i = 0; i < kDedicatedLobbyMaxSlots; ++i) {
        const auto& sl = slots_[static_cast<std::size_t>(i)];
        if (!sl.active) {
            continue;
        }
        const auto slotNum = static_cast<std::uint8_t>(i + 1);
        QJsonObject p;
        p.insert(QStringLiteral("slot"), int(slotNum));
        p.insert(QStringLiteral("name"), sl.name);
        p.insert(QStringLiteral("human"), sl.human);
        p.insert(QStringLiteral("team"), (sl.team % 2) + 1);
        p.insert(QStringLiteral("ready"), sl.human && readyPeers_.count(slotNum) != 0u);
        if (const auto rtt = server_.peerRttMs(slotNum); rtt.has_value()) {
            p.insert(QStringLiteral("rtt_ms"), int(*rtt));
        }
        playersArr.append(p);
    }
    obj.insert(QStringLiteral("players"), playersArr);

    QJsonArray specsArr;
    for (const auto& [sid, spName] : server_.spectatorNames()) {
        QJsonObject s;
        s.insert(QStringLiteral("id"), int(sid));
        s.insert(QStringLiteral("name"), spName);
        specsArr.append(s);
    }
    obj.insert(QStringLiteral("spectators"), specsArr);

    QJsonObject statsObj;
    const auto& st = server_.stats();
    statsObj.insert(QStringLiteral("rx_packets"), qint64(st.rxPackets));
    statsObj.insert(QStringLiteral("tx_packets"), qint64(st.txPackets));
    statsObj.insert(QStringLiteral("udp_tx_packets"), qint64(st.udpTxPackets));
    statsObj.insert(QStringLiteral("tcp_tx_packets"), qint64(st.tcpTxPackets));
    statsObj.insert(QStringLiteral("rejected_packets"), qint64(st.rejectedPackets));
    obj.insert(QStringLiteral("stats"), statsObj);
    return obj;
}

void QtDedicatedLobbyServer::onStatusHttpNewConnection() {
    while (statusHttpServer_ && statusHttpServer_->hasPendingConnections()) {
        QTcpSocket* sock = statusHttpServer_->nextPendingConnection();
        if (!sock) {
            continue;
        }
        statusHttpBuffers_[sock] = QByteArray{};
        connect(sock, &QTcpSocket::readyRead, this, &QtDedicatedLobbyServer::onStatusHttpReadyRead);
        connect(sock, &QTcpSocket::disconnected, this,
                &QtDedicatedLobbyServer::onStatusHttpDisconnected);
        QTimer::singleShot(3000, sock, [sock]() {
            if (sock->state() == QAbstractSocket::ConnectedState) {
                sock->disconnectFromHost();
            }
        });
    }
}

void QtDedicatedLobbyServer::onStatusHttpReadyRead() {
    auto* sock = qobject_cast<QTcpSocket*>(sender());
    if (!sock) {
        return;
    }
    auto it = statusHttpBuffers_.find(sock);
    if (it == statusHttpBuffers_.end()) {
        return;
    }
    const qsizetype remaining = kMaxStatusHttpRequestBytes - it->second.size();
    if (remaining <= 0) {
        sock->disconnectFromHost();
        return;
    }
    it->second.append(sock->read(remaining));
    const qsizetype headerEnd = it->second.indexOf("\r\n\r\n");
    if (headerEnd < 0) {
        if (it->second.size() >= kMaxStatusHttpRequestBytes) {
            sock->disconnectFromHost();
        }
        return;
    }
    const QByteArray req = it->second.left(headerEnd);
    statusHttpBuffers_.erase(it);
    handleStatusHttpRequest(sock, req);
}

void QtDedicatedLobbyServer::onStatusHttpDisconnected() {
    auto* sock = qobject_cast<QTcpSocket*>(sender());
    if (!sock) {
        return;
    }
    statusHttpBuffers_.erase(sock);
    sock->deleteLater();
}

void QtDedicatedLobbyServer::handleStatusHttpRequest(QTcpSocket* sock,
                                                     const QByteArray& rawRequest) {
    if (!sock) {
        return;
    }
    const qsizetype lineEnd = rawRequest.indexOf("\r\n");
    const QByteArray firstLine = (lineEnd >= 0) ? rawRequest.left(lineEnd) : rawRequest;
    const QList<QByteArray> tokens = firstLine.split(' ');
    const QByteArray method = tokens.size() >= 1 ? tokens[0] : QByteArray{};
    QByteArray target = tokens.size() >= 2 ? tokens[1] : QByteArray{"/"};
    if (const qsizetype qPos = target.indexOf('?'); qPos >= 0) {
        target = target.left(qPos);
    }

    QByteArray statusLine = "HTTP/1.1 200 OK";
    QByteArray body;
    if (method != "GET" && method != "HEAD") {
        statusLine = "HTTP/1.1 405 Method Not Allowed";
        body = R"({"error":"method_not_allowed"})";
    } else if (target == "/health") {
        body = R"({"ok":true})";
    } else if (target == "/status" || target == "/") {
        body = QJsonDocument(buildStatusJson()).toJson(QJsonDocument::Compact);
    } else {
        statusLine = "HTTP/1.1 404 Not Found";
        body = R"({"error":"not_found"})";
    }

    QByteArray resp;
    resp.reserve(body.size() + 192);
    resp.append(statusLine);
    resp.append("\r\nContent-Type: application/json; charset=utf-8\r\n");
    resp.append("Cache-Control: no-store\r\n");
    resp.append("Connection: close\r\nContent-Length: ");
    resp.append(QByteArray::number(body.size()));
    resp.append("\r\n\r\n");
    if (method != "HEAD") {
        resp.append(body);
    }
    sock->write(resp);
    sock->flush();
    sock->disconnectFromHost();
}

int QtDedicatedLobbyServer::connectedHumanCount() const {
    int count = 0;
    for (const auto& s : slots_) {
        if (s.active && s.human) {
            ++count;
        }
    }
    return count;
}

void QtDedicatedLobbyServer::syncAiFillers() {
    int aiPlaced = 0;
    int aiOrdinal = 1;
    for (int i = 0; i < int(config_.maxPlayers); ++i) {
        auto& sl = slots_[static_cast<std::size_t>(i)];
        if (sl.human) {
            continue;
        }
        if (aiPlaced < config_.aiFillers) {
            sl.active = true;
            sl.human = false;
            sl.name = QStringLiteral("AI Wizard %1").arg(aiOrdinal++);
            sl.portraitIndex = defaultPortraitForSlot(i);
            sl.colourIndex = defaultColourForSlot(i);
            sl.handicap = 0;
            sl.team = i % 2;
            sl.loadout.reset();
            ++aiPlaced;
        } else {
            sl = SlotState{};
        }
    }
}

void QtDedicatedLobbyServer::refreshLanBeacon() {
    if (config_.lanDiscoveryPort == 0u || !server_.isListening()) {
        return;
    }
    const int rejoinable = static_cast<int>(server_.host().droppedMatchPeerCount());
    const bool spectatable = inMatch_ && config_.allowSpectators &&
                             server_.host().activePeerCount() > 0u;
    if (inMatch_) {
        if ((!spectatable && rejoinable <= 0) || server_.host().activePeerCount() == 0u) {
            lanBeacon_.stop();
            return;
        }
        if (!lanBeacon_.isActive()) {
            (void)lanBeacon_.start(config_.lanDiscoveryPort);
        }
    } else if (!lanBeacon_.isActive()) {
        return;
    }
    LanDiscoveredGame info;
    info.id = QStringLiteral("ded-%1-%2").arg(server_.listenPort()).arg(config_.gameName);
    info.port = server_.listenPort();
    info.gameName = config_.gameName;
    info.mapName = config_.mapName;
    info.currentPlayers = connectedHumanCount();
    info.maxPlayers = int(config_.maxPlayers);
    info.protocolVersion = kDedicatedLobbyProtocolVersion;
    info.sp1Balance = config_.sp1Balance;
    info.dedicated = true;
    info.passwordRequired = server_.isPasswordRequired();
    info.tlsRequired = server_.isTlsEnabled();
    info.inProgress = inMatch_;
    info.rejoinableSlots = inMatch_ ? rejoinable : 0;
    info.spectatable = spectatable;
    lanBeacon_.setBeaconInfo(std::move(info));
}

QByteArray QtDedicatedLobbyServer::buildLobbyStateJson(const QString& kind,
                                                       bool rejoin,
                                                       bool spectate) const {
    int humanMask = 0;
    for (int i = 0; i < kDedicatedLobbyMaxSlots; ++i) {
        if (slots_[static_cast<std::size_t>(i)].active &&
            slots_[static_cast<std::size_t>(i)].human) {
            humanMask |= (1 << i);
        }
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("k"), kind);
    if (rejoin) {
        obj.insert(QStringLiteral("rejoin"), true);
    }
    if (spectate) {
        obj.insert(QStringLiteral("spectate"), true);
    }
    obj.insert(QStringLiteral("pv"), kDedicatedLobbyProtocolVersion);
    obj.insert(QStringLiteral("sp1"), config_.sp1Balance);
    if (!config_.mapChecksum.isEmpty()) {
        obj.insert(QStringLiteral("mc"), config_.mapChecksum);
    }
    obj.insert(QStringLiteral("df"), int(delayFrames_));
    obj.insert(QStringLiteral("ai"), config_.aiFillers);
    obj.insert(QStringLiteral("tm"), config_.teamMode);
    obj.insert(QStringLiteral("hs"), humanMask);
    obj.insert(QStringLiteral("g"), config_.gameName.left(32));
    obj.insert(QStringLiteral("mi"), config_.mapId);
    obj.insert(QStringLiteral("mn"), config_.mapName.left(32));
    obj.insert(QStringLiteral("s"), int(seed_));
    QJsonArray vals;
    for (int v : config_.ruleValues) {
        vals.append(v);
    }
    obj.insert(QStringLiteral("v"), vals);
    QJsonArray players;
    for (int i = 0; i < kDedicatedLobbyMaxSlots; ++i) {
        const auto& p = slots_[static_cast<std::size_t>(i)];
        QJsonObject po;
        if (p.active) {
            po.insert(QStringLiteral("a"), true);
            po.insert(QStringLiteral("n"), p.name.left(20));
            po.insert(QStringLiteral("p"), p.portraitIndex);
            po.insert(QStringLiteral("c"), p.colourIndex);
            po.insert(QStringLiteral("h"), p.handicap);
            if (!p.human) {
                po.insert(QStringLiteral("ai"), true);
            } else if (readyPeers_.count(static_cast<std::uint8_t>(i + 1)) != 0u) {
                po.insert(QStringLiteral("r"), true);
            }
            if (config_.teamMode == 1) {
                po.insert(QStringLiteral("t"), p.team % 2);
            }
        } else {
            po.insert(QStringLiteral("a"), false);
        }
        players.append(po);
    }
    obj.insert(QStringLiteral("pl"), players);
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

void QtDedicatedLobbyServer::broadcastLobbyState(const QString& kind) {
    if (!server_.isListening()) {
        return;
    }
    for (int i = 0; i < kDedicatedLobbyMaxSlots; ++i) {
        const auto& sl = slots_[static_cast<std::size_t>(i)];
        const std::int8_t team =
            (config_.teamMode == 1 && sl.active) ? static_cast<std::int8_t>(sl.team % 2)
                                                 : static_cast<std::int8_t>(-1);
        server_.setPeerTeam(static_cast<std::uint8_t>(i + 1), team);
    }
    delayFrames_ = recommendedLockstepDelayFramesForRttMs(server_.maxPeerRttMs());
    const QByteArray compact = buildLobbyStateJson(kind, /*rejoin=*/false);
    (void)server_.broadcastSessionControl(
        std::string_view(compact.constData(), static_cast<std::size_t>(compact.size())));
}

void QtDedicatedLobbyServer::sendLoadoutToPeer(std::uint8_t peerSlot, int slotIdx) {
    if (slotIdx < 0 || slotIdx >= kDedicatedLobbyMaxSlots) {
        return;
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("k"), QStringLiteral("loadout"));
    obj.insert(QStringLiteral("sl"), slotIdx);
    obj.insert(QStringLiteral("lo"),
               encodeLoadoutCompact(slots_[static_cast<std::size_t>(slotIdx)].loadout));
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    (void)server_.sendSessionControlToPeer(
        peerSlot, std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

void QtDedicatedLobbyServer::sendLoadoutToSpectator(std::uint8_t spectatorId, int slotIdx) {
    if (slotIdx < 0 || slotIdx >= kDedicatedLobbyMaxSlots) {
        return;
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("k"), QStringLiteral("loadout"));
    obj.insert(QStringLiteral("sl"), slotIdx);
    obj.insert(QStringLiteral("lo"),
               encodeLoadoutCompact(slots_[static_cast<std::size_t>(slotIdx)].loadout));
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    (void)server_.sendSessionControlToSpectator(
        spectatorId, std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

void QtDedicatedLobbyServer::broadcastLoadout(int slotIdx) {
    if (slotIdx < 0 || slotIdx >= kDedicatedLobbyMaxSlots) {
        return;
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("k"), QStringLiteral("loadout"));
    obj.insert(QStringLiteral("sl"), slotIdx);
    obj.insert(QStringLiteral("lo"),
               encodeLoadoutCompact(slots_[static_cast<std::size_t>(slotIdx)].loadout));
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    (void)server_.broadcastSessionControl(
        std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

void QtDedicatedLobbyServer::resetLobbyForNextMatch(bool notifyPeers) {
    inMatch_ = false;
    readyPeers_.clear();
    ++seed_;
    server_.resetForNewMatch();
    syncAiFillers();
    if (notifyPeers && connectedHumanCount() > 0) {
        broadcastLobbyState(QStringLiteral("rematch"));
    }
    if (config_.lanDiscoveryPort != 0u && !lanBeacon_.isActive()) {
        (void)lanBeacon_.start(config_.lanDiscoveryPort);
    }
    refreshLanBeacon();
    Q_EMIT lobbyResetForRematch(seed_);
    Q_EMIT logMessage(QStringLiteral("Lobby reset for next match (seed=%1)").arg(seed_));
}

void QtDedicatedLobbyServer::onPeerSessionSetup(quint8 peerSlot, const QString& peerName) {
    if (peerSlot < 1u || peerSlot > kDedicatedLobbyMaxSlots) {
        return;
    }
    const int idx = int(peerSlot - 1u);
    auto& sl = slots_[static_cast<std::size_t>(idx)];
    sl.active = true;
    sl.human = true;
    sl.name = peerName.trimmed().isEmpty() ? QStringLiteral("Wizard %1").arg(peerSlot)
                                           : peerName.trimmed();
    sl.portraitIndex = defaultPortraitForSlot(idx);
    sl.colourIndex = defaultColourForSlot(idx);
    sl.handicap = 0;
    sl.team = idx % 2;
    sl.loadout.reset();
    readyPeers_.erase(peerSlot);

    syncAiFillers();
    broadcastLobbyState(QStringLiteral("sync"));
    for (int i = 0; i < kDedicatedLobbyMaxSlots; ++i) {
        if (slots_[static_cast<std::size_t>(i)].loadout.has_value()) {
            broadcastLoadout(i);
        }
    }
    refreshLanBeacon();
    Q_EMIT playerJoined(peerSlot, sl.name);
    Q_EMIT logMessage(
        QStringLiteral("Player '%1' joined slot %2 (%3/%4)")
            .arg(sl.name)
            .arg(peerSlot)
            .arg(connectedHumanCount())
            .arg(config_.maxPlayers));
}

void QtDedicatedLobbyServer::onPeerSessionControl(quint8 peerSlot, const QString& jsonText) {
    if (peerSlot < 1u || peerSlot > kDedicatedLobbyMaxSlots) {
        return;
    }
    const int idx = int(peerSlot - 1u);
    const QJsonDocument doc = QJsonDocument::fromJson(jsonText.toUtf8());
    if (!doc.isObject()) {
        return;
    }
    const QJsonObject obj = doc.object();
    const QString kind = obj.value(QStringLiteral("k")).toString();

    if (kind == QStringLiteral("hello")) {
        const int pv = obj.value(QStringLiteral("pv")).toInt(-1);
        const bool sp1 = obj.value(QStringLiteral("sp1")).toBool(false);
        QString mismatch;
        if (pv != kDedicatedLobbyProtocolVersion) {
            mismatch = QStringLiteral("Protocol version mismatch (Server v%1 vs Client v%2)")
                           .arg(kDedicatedLobbyProtocolVersion)
                           .arg(pv);
        } else if (sp1 != config_.sp1Balance) {
            mismatch = QStringLiteral("Rules mismatch: Server SP1 Balance is %1, Client is %2")
                           .arg(config_.sp1Balance ? QStringLiteral("ON") : QStringLiteral("OFF"),
                                sp1 ? QStringLiteral("ON") : QStringLiteral("OFF"));
        }
        if (!mismatch.isEmpty()) {
            (void)server_.kickPeer(peerSlot, mismatch.toStdString());
            Q_EMIT logMessage(
                QStringLiteral("Rejected slot %1: %2").arg(peerSlot).arg(mismatch));
        }
        return;
    }

    if (kind == QStringLiteral("pref") && !inMatch_) {
        auto& sl = slots_[static_cast<std::size_t>(idx)];
        if (sl.active && sl.human) {
            sl.portraitIndex = std::clamp(obj.value(QStringLiteral("p")).toInt(sl.portraitIndex),
                                          0, 11);
            sl.colourIndex = std::clamp(obj.value(QStringLiteral("c")).toInt(sl.colourIndex),
                                        0, 7);
            sl.handicap = std::clamp(obj.value(QStringLiteral("h")).toInt(sl.handicap), 0, 50);
            if (config_.teamMode == 1 && obj.contains(QStringLiteral("t"))) {
                sl.team = std::abs(obj.value(QStringLiteral("t")).toInt(sl.team)) % 2;
            }
            broadcastLobbyState(QStringLiteral("sync"));
        }
        return;
    }

    if (kind == QStringLiteral("loadout") && !inMatch_) {
        slots_[static_cast<std::size_t>(idx)].loadout =
            decodeLoadoutCompact(obj.value(QStringLiteral("lo")).toArray());
        broadcastLoadout(idx);
        return;
    }

    if (kind == QStringLiteral("rematch") && inMatch_) {
        resetLobbyForNextMatch(/*notifyPeers=*/true);
    }
}

void QtDedicatedLobbyServer::onPeerRttUpdated(quint8, quint32) {
    if (inMatch_) {
        return;
    }
    const std::int32_t nextDelay = recommendedLockstepDelayFramesForRttMs(server_.maxPeerRttMs());
    if (nextDelay != delayFrames_) {
        delayFrames_ = nextDelay;
        broadcastLobbyState(QStringLiteral("sync"));
    }
}

void QtDedicatedLobbyServer::onPeerLobbyReady(quint8 peerSlot, const QString& peerName) {
    readyPeers_.insert(peerSlot);
    if (!inMatch_) {
        broadcastLobbyState(QStringLiteral("sync"));
    }
    Q_EMIT logMessage(QStringLiteral("Player '%1' (slot %2) is Ready (%3/%4)")
                          .arg(peerName)
                          .arg(peerSlot)
                          .arg(readyPeers_.size())
                          .arg(connectedHumanCount()));
}

void QtDedicatedLobbyServer::onPeerDisconnected(quint8 peerSlot) {
    if (peerSlot >= 1u && peerSlot <= kDedicatedLobbyMaxSlots) {
        if (inMatch_) {
            // Preserve slot visual/loadout metadata during an active match for mid-game reconnect.
            slots_[static_cast<std::size_t>(peerSlot - 1u)].human = false;
        } else {
            slots_[static_cast<std::size_t>(peerSlot - 1u)] = SlotState{};
        }
        readyPeers_.erase(peerSlot);
    }
    Q_EMIT playerLeft(peerSlot);
    Q_EMIT logMessage(
        QStringLiteral("Player in slot %1 disconnected (%2 remaining)")
            .arg(peerSlot)
            .arg(connectedHumanCount()));
    if (inMatch_ && server_.host().activePeerCount() == 0u) {
        // Match finished / everyone left: automatically reset persistent dedicated server.
        for (auto& s : slots_) {
            s = SlotState{};
        }
        resetLobbyForNextMatch(/*notifyPeers=*/false);
        return;
    }
    if (inMatch_) {
        // Re-advertise LAN beacon as [In Progress • Rejoin] while a human slot is dropped.
        refreshLanBeacon();
        return;
    }
    syncAiFillers();
    if (connectedHumanCount() > 0) {
        broadcastLobbyState(QStringLiteral("sync"));
    }
    refreshLanBeacon();
}

void QtDedicatedLobbyServer::onPeerReconnecting(quint8 peerSlot, const QString& peerName) {
    if (peerSlot < 1u || peerSlot > kDedicatedLobbyMaxSlots) {
        return;
    }
    const int idx = int(peerSlot - 1u);
    auto& sl = slots_[static_cast<std::size_t>(idx)];
    sl.active = true;
    sl.human = true;
    if (!peerName.trimmed().isEmpty()) {
        sl.name = peerName.trimmed();
    }
    for (int i = 0; i < kDedicatedLobbyMaxSlots; ++i) {
        if (slots_[static_cast<std::size_t>(i)].loadout.has_value()) {
            sendLoadoutToPeer(peerSlot, i);
        }
    }
    const QByteArray compact = buildLobbyStateJson(QStringLiteral("start"), /*rejoin=*/true);
    (void)server_.sendSessionControlToPeer(
        peerSlot, std::string_view(compact.constData(), static_cast<std::size_t>(compact.size())));
    Q_EMIT logMessage(
        QStringLiteral("Player '%1' reconnecting to slot %2 — streaming snapshot...")
            .arg(sl.name)
            .arg(peerSlot));
}

void QtDedicatedLobbyServer::onPeerRejoined(quint8 peerSlot,
                                            const QString& peerName,
                                            quint32 rejoinFrame) {
    refreshLanBeacon();
    Q_EMIT playerJoined(peerSlot, peerName);
    Q_EMIT logMessage(
        QStringLiteral("Player '%1' reclaimed slot %2 at frame %3")
            .arg(peerName)
            .arg(peerSlot)
            .arg(rejoinFrame));
}

void QtDedicatedLobbyServer::onSpectatorJoining(quint8 spectatorId, const QString& name) {
    for (int i = 0; i < kDedicatedLobbyMaxSlots; ++i) {
        if (slots_[static_cast<std::size_t>(i)].loadout.has_value()) {
            sendLoadoutToSpectator(spectatorId, i);
        }
    }
    const QByteArray compact =
        buildLobbyStateJson(QStringLiteral("start"), /*rejoin=*/false, /*spectate=*/true);
    (void)server_.sendSessionControlToSpectator(
        spectatorId, std::string_view(compact.constData(), static_cast<std::size_t>(compact.size())));
    Q_EMIT logMessage(
        QStringLiteral("Spectator '%1' (#%2) joining — streaming snapshot...")
            .arg(name)
            .arg(spectatorId));
}

void QtDedicatedLobbyServer::onSpectatorConnected(quint8 spectatorId,
                                                  const QString& name) {
    Q_EMIT logMessage(
        QStringLiteral("Spectator '%1' (#%2) is live (%3 spectator(s))")
            .arg(name)
            .arg(spectatorId)
            .arg(server_.spectatorCount()));
}

void QtDedicatedLobbyServer::onSpectatorDisconnected(quint8 spectatorId) {
    Q_EMIT logMessage(
        QStringLiteral("Spectator #%1 disconnected (%2 remaining)")
            .arg(spectatorId)
            .arg(server_.spectatorCount()));
}

void QtDedicatedLobbyServer::onAboutToStartSession() {
    // Synchronously broadcast loadouts and final "start" JSON strictly BEFORE SessionStart
    // so every connected peer locks in identical delayFrames, seed, map, and loadouts.
    for (int i = 0; i < kDedicatedLobbyMaxSlots; ++i) {
        if (slots_[static_cast<std::size_t>(i)].loadout.has_value()) {
            broadcastLoadout(i);
        }
    }
    broadcastLobbyState(QStringLiteral("start"));
}

void QtDedicatedLobbyServer::onSessionStarted() {
    inMatch_ = true;
    ++matchesStarted_;
    refreshLanBeacon();
    Q_EMIT matchStarted(matchesStarted_, seed_, delayFrames_);
    Q_EMIT logMessage(
        QStringLiteral("Match #%1 started (seed=%2, players=%3, delay=%4t)")
            .arg(matchesStarted_)
            .arg(seed_)
            .arg(connectedHumanCount())
            .arg(delayFrames_));
}

QString QtDedicatedLobbyServer::executeAdminCommand(const QString& commandLine) {
    const QString trimmed = commandLine.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    const QStringList parts = trimmed.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const QString cmd = parts.front().toLower();

    if (cmd == QStringLiteral("help") || cmd == QStringLiteral("?")) {
        return QStringLiteral(
            "Commands: status | kick <slot> [reason] | kickspec <id> [reason] | "
            "ban <slot|ip> [reason] | unban <ip> | bans | password <secret|clear> | "
            "map <id> [name] | teams <ffa|teams> | ai <0..7> | say <msg> | rematch | "
            "mute-spectators <on|off> | quit");
    }

    if (cmd == QStringLiteral("status")) {
        QStringList lines;
        lines << QStringLiteral("Server: '%1' | State: %2 | Port: %3 | Map: %4 (%5) | Seed: %6 | Teams: %7 | Password: %8 | SpecMute: %9")
                     .arg(config_.gameName,
                          inMatch_ ? QStringLiteral("IN_MATCH") : QStringLiteral("LOBBY"))
                     .arg(listenPort())
                     .arg(config_.mapName, config_.mapId)
                     .arg(seed_)
                     .arg(config_.teamMode == 1 ? QStringLiteral("TwoTeams") : QStringLiteral("FFA"),
                          server_.isPasswordRequired() ? QStringLiteral("ON") : QStringLiteral("OFF"),
                          server_.isSpectatorChatMuted() ? QStringLiteral("ON")
                                                         : QStringLiteral("OFF"));
        if (statusHttpPort() != 0u) {
            lines << QStringLiteral("HTTP Status: http://%1:%2/status")
                         .arg(statusHttpServer_->serverAddress().toString())
                         .arg(statusHttpPort());
        }
        if (!relayBridge_.roomCode().isEmpty()) {
            lines << QStringLiteral("Relay Room Code: %1").arg(relayBridge_.roomCode());
        }
        lines << QStringLiteral("Players (%1/%2 human, %3 spectators):")
                     .arg(connectedHumanCount())
                     .arg(config_.maxPlayers)
                     .arg(server_.spectatorCount());
        for (int i = 0; i < kDedicatedLobbyMaxSlots; ++i) {
            const auto& sl = slots_[static_cast<std::size_t>(i)];
            if (!sl.active) {
                continue;
            }
            const auto slotNum = static_cast<std::uint8_t>(i + 1);
            const QString role = sl.human ? QStringLiteral("Human") : QStringLiteral("AI");
            const QString readyStr =
                (sl.human && readyPeers_.count(slotNum) != 0u) ? QStringLiteral(" [Ready]") : QString{};
            const QString teamStr =
                config_.teamMode == 1 ? QStringLiteral(" [T%1]").arg((sl.team % 2) + 1) : QString{};
            const auto rtt = server_.peerRttMs(slotNum);
            const QString rttStr =
                rtt.has_value() ? QStringLiteral(" (%1 ms)").arg(*rtt) : QString{};
            lines << QStringLiteral("  Slot %1: %2 (%3)%4%5%6")
                         .arg(slotNum)
                         .arg(sl.name, role, teamStr, readyStr, rttStr);
        }
        const auto specs = server_.spectatorNames();
        for (const auto& [specId, spName] : specs) {
            lines << QStringLiteral("  Spectator #%1: %2").arg(specId).arg(spName);
        }
        const auto bans = server_.bannedAddresses();
        if (!bans.empty()) {
            QStringList bList;
            for (const auto& ip : bans) {
                bList << ip;
            }
            lines << QStringLiteral("Banned IPs: %1").arg(bList.join(QStringLiteral(", ")));
        }
        return lines.join(QLatin1Char('\n'));
    }

    if (cmd == QStringLiteral("kick")) {
        if (parts.size() < 2) {
            return QStringLiteral("Usage: kick <slot 1..8> [reason]");
        }
        bool ok = false;
        const int slot = parts[1].toInt(&ok);
        if (!ok || slot < 1 || slot > kDedicatedLobbyMaxSlots) {
            return QStringLiteral("Invalid slot '%1' (expected 1..8)").arg(parts[1]);
        }
        const QString reason =
            parts.size() > 2 ? parts.mid(2).join(QLatin1Char(' ')) : QStringLiteral("Kicked by admin");
        if (!server_.kickPeer(static_cast<std::uint8_t>(slot), reason.toStdString())) {
            return QStringLiteral("No active player in slot %1").arg(slot);
        }
        Q_EMIT logMessage(QStringLiteral("Admin kicked slot %1 (%2)").arg(slot).arg(reason));
        return QStringLiteral("Kicked slot %1 (%2)").arg(slot).arg(reason);
    }

    if (cmd == QStringLiteral("kickspec")) {
        if (parts.size() < 2) {
            return QStringLiteral("Usage: kickspec <spectatorId 1..8> [reason]");
        }
        bool ok = false;
        const int sid = parts[1].toInt(&ok);
        if (!ok || sid < 1 || sid > int(kMaxSpectators)) {
            return QStringLiteral("Invalid spectator id '%1'").arg(parts[1]);
        }
        const QString reason =
            parts.size() > 2 ? parts.mid(2).join(QLatin1Char(' ')) : QStringLiteral("Removed by admin");
        if (!server_.kickSpectator(static_cast<std::uint8_t>(sid), reason.toStdString())) {
            return QStringLiteral("No active spectator #%1").arg(sid);
        }
        Q_EMIT logMessage(QStringLiteral("Admin kicked spectator #%1 (%2)").arg(sid).arg(reason));
        return QStringLiteral("Kicked spectator #%1").arg(sid);
    }

    if (cmd == QStringLiteral("ban")) {
        if (parts.size() < 2) {
            return QStringLiteral("Usage: ban <slot 1..8 | IP> [reason]");
        }
        const QString target = parts[1];
        const QString reason =
            parts.size() > 2 ? parts.mid(2).join(QLatin1Char(' ')) : QStringLiteral("Banned by admin");
        bool isSlot = false;
        const int slot = target.toInt(&isSlot);
        if (isSlot && slot >= 1 && slot <= kDedicatedLobbyMaxSlots) {
            const auto addr = server_.peerAddress(static_cast<std::uint8_t>(slot));
            if (!addr.has_value()) {
                return QStringLiteral("No connected player in slot %1").arg(slot);
            }
            (void)server_.banAddress(*addr);
            (void)saveBansToFile();
            (void)server_.kickPeer(static_cast<std::uint8_t>(slot), reason.toStdString());
            Q_EMIT logMessage(
                QStringLiteral("Admin banned slot %1 (%2)").arg(slot).arg(addr->toString()));
            return QStringLiteral("Banned IP %1 (slot %2)").arg(addr->toString()).arg(slot);
        }
        QHostAddress parsed(target);
        if (parsed.isNull()) {
            return QStringLiteral("Invalid slot or IP address '%1'").arg(target);
        }
        (void)server_.banAddress(parsed);
        (void)saveBansToFile();
        // Kick any currently connected peers matching the banned IP.
        for (std::uint8_t s = 1u; s <= kDedicatedLobbyMaxSlots; ++s) {
            if (const auto pa = server_.peerAddress(s); pa && server_.isAddressBanned(*pa)) {
                (void)server_.kickPeer(s, reason.toStdString());
            }
        }
        Q_EMIT logMessage(QStringLiteral("Admin banned IP %1").arg(parsed.toString()));
        return QStringLiteral("Banned IP %1").arg(parsed.toString());
    }

    if (cmd == QStringLiteral("unban")) {
        if (parts.size() < 2) {
            return QStringLiteral("Usage: unban <IP>");
        }
        QHostAddress parsed(parts[1]);
        if (parsed.isNull()) {
            return QStringLiteral("Invalid IP address '%1'").arg(parts[1]);
        }
        if (!server_.unbanAddress(parsed)) {
            return QStringLiteral("IP %1 was not banned").arg(parsed.toString());
        }
        (void)saveBansToFile();
        Q_EMIT logMessage(QStringLiteral("Admin unbanned IP %1").arg(parsed.toString()));
        return QStringLiteral("Unbanned IP %1").arg(parsed.toString());
    }

    if (cmd == QStringLiteral("password")) {
        if (parts.size() < 2) {
            return QStringLiteral("Password is currently %1 (usage: password <secret|clear>)")
                .arg(server_.isPasswordRequired() ? QStringLiteral("SET") : QStringLiteral("NONE"));
        }
        const QString arg = parts.mid(1).join(QLatin1Char(' ')).trimmed();
        if (arg.compare(QStringLiteral("clear"), Qt::CaseInsensitive) == 0 ||
            arg.compare(QStringLiteral("off"), Qt::CaseInsensitive) == 0 ||
            arg.compare(QStringLiteral("none"), Qt::CaseInsensitive) == 0) {
            config_.password.clear();
            server_.setRoomPassword(QString{});
            refreshLanBeacon();
            Q_EMIT logMessage(QStringLiteral("Admin cleared room password"));
            return QStringLiteral("Room password cleared");
        }
        config_.password = arg;
        server_.setRoomPassword(arg);
        refreshLanBeacon();
        Q_EMIT logMessage(QStringLiteral("Admin updated room password"));
        return QStringLiteral("Room password updated");
    }

    if (cmd == QStringLiteral("bans")) {
        const auto bans = server_.bannedAddresses();
        if (bans.empty()) {
            return QStringLiteral("No banned IPs.");
        }
        QStringList out;
        for (const auto& ip : bans) {
            out << ip;
        }
        return QStringLiteral("Banned IPs: %1").arg(out.join(QStringLiteral(", ")));
    }

    if (cmd == QStringLiteral("map")) {
        if (inMatch_) {
            return QStringLiteral("Cannot change map while a match is in progress (run 'rematch' first)");
        }
        if (parts.size() < 2) {
            return QStringLiteral("Usage: map <mapId> [mapName]");
        }
        config_.mapId = parts[1];
        config_.mapName = parts.size() > 2 ? parts.mid(2).join(QLatin1Char(' ')) : parts[1];
        broadcastLobbyState(QStringLiteral("sync"));
        refreshLanBeacon();
        Q_EMIT logMessage(QStringLiteral("Admin changed map to %1 (%2)").arg(config_.mapName, config_.mapId));
        return QStringLiteral("Map changed to %1 (%2)").arg(config_.mapName, config_.mapId);
    }

    if (cmd == QStringLiteral("teams")) {
        if (inMatch_) {
            return QStringLiteral("Cannot change team mode while a match is in progress");
        }
        if (parts.size() < 2) {
            return QStringLiteral("Usage: teams <ffa|teams>");
        }
        const QString modeArg = parts[1].toLower();
        if (modeArg == QStringLiteral("teams") || modeArg == QStringLiteral("2v2") ||
            modeArg == QStringLiteral("4v4")) {
            config_.teamMode = 1;
        } else if (modeArg == QStringLiteral("ffa")) {
            config_.teamMode = 0;
        } else {
            return QStringLiteral("Unknown team mode '%1' (expected ffa or teams)").arg(parts[1]);
        }
        broadcastLobbyState(QStringLiteral("sync"));
        return QStringLiteral("Team mode set to %1")
            .arg(config_.teamMode == 1 ? QStringLiteral("TwoTeams") : QStringLiteral("FFA"));
    }

    if (cmd == QStringLiteral("ai")) {
        if (inMatch_) {
            return QStringLiteral("Cannot change AI fillers while a match is in progress");
        }
        if (parts.size() < 2) {
            return QStringLiteral("Usage: ai <0..7>");
        }
        bool ok = false;
        const int count = parts[1].toInt(&ok);
        if (!ok || count < 0 || count > 7) {
            return QStringLiteral("Invalid AI count '%1' (expected 0..7)").arg(parts[1]);
        }
        config_.aiFillers = count;
        syncAiFillers();
        broadcastLobbyState(QStringLiteral("sync"));
        return QStringLiteral("AI fillers set to %1").arg(config_.aiFillers);
    }

    if (cmd == QStringLiteral("say")) {
        if (parts.size() < 2) {
            return QStringLiteral("Usage: say <message>");
        }
        const QString msg = parts.mid(1).join(QLatin1Char(' '));
        (void)server_.broadcastServerChat(msg.toStdString());
        return QStringLiteral("Broadcast: [Server]: %1").arg(msg);
    }

    if (cmd == QStringLiteral("rematch")) {
        resetLobbyForNextMatch(/*notifyPeers=*/true);
        return QStringLiteral("Lobby reset for rematch (seed=%1)").arg(seed_);
    }

    if (cmd == QStringLiteral("mute-spectators") || cmd == QStringLiteral("mutespec")) {
        bool nextMuted = !server_.isSpectatorChatMuted();
        if (parts.size() >= 2) {
            const QString arg = parts[1].toLower();
            if (arg == QStringLiteral("on") || arg == QStringLiteral("1") ||
                arg == QStringLiteral("true")) {
                nextMuted = true;
            } else if (arg == QStringLiteral("off") || arg == QStringLiteral("0") ||
                       arg == QStringLiteral("false")) {
                nextMuted = false;
            } else {
                return QStringLiteral("Usage: mute-spectators <on|off>");
            }
        }
        server_.setSpectatorChatMuted(nextMuted);
        return QStringLiteral("Spectator chat muted: %1")
            .arg(nextMuted ? QStringLiteral("ON") : QStringLiteral("OFF"));
    }

    return QStringLiteral("Unknown command '%1' (type 'help')").arg(cmd);
}

} // namespace mnm::net
