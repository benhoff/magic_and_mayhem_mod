#include "dedicated_server.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

namespace mnm::net {

namespace {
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
    if (!server_.startListening(config_.bindAddress, config_.port, error)) {
        return false;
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
        (void)relayBridge_.start(relayAddr, config_.relayPort, server_.listenPort(),
                                 config_.preferredRoomCode);
    }
    Q_EMIT logMessage(
        QStringLiteral("Dedicated server '%1' listening on %2:%3 (UDP fast-path=%4, max=%5)")
            .arg(config_.gameName, server_.listenAddress().toString())
            .arg(server_.listenPort())
            .arg(server_.isHybridUdpListening() ? QStringLiteral("on") : QStringLiteral("off"))
            .arg(config_.maxPlayers));
    return true;
}

void QtDedicatedLobbyServer::stop() {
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
            "ban <slot|ip> [reason] | unban <ip> | bans | map <id> [name] | "
            "teams <ffa|teams> | ai <0..7> | say <msg> | rematch | "
            "mute-spectators <on|off> | quit");
    }

    if (cmd == QStringLiteral("status")) {
        QStringList lines;
        lines << QStringLiteral("Server: '%1' | State: %2 | Port: %3 | Map: %4 (%5) | Seed: %6 | Teams: %7 | SpecMute: %8")
                     .arg(config_.gameName,
                          inMatch_ ? QStringLiteral("IN_MATCH") : QStringLiteral("LOBBY"))
                     .arg(listenPort())
                     .arg(config_.mapName, config_.mapId)
                     .arg(seed_)
                     .arg(config_.teamMode == 1 ? QStringLiteral("TwoTeams") : QStringLiteral("FFA"),
                          server_.isSpectatorChatMuted() ? QStringLiteral("ON")
                                                         : QStringLiteral("OFF"));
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
        Q_EMIT logMessage(QStringLiteral("Admin unbanned IP %1").arg(parsed.toString()));
        return QStringLiteral("Unbanned IP %1").arg(parsed.toString());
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
