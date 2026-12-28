// Persistent standalone dedicated lobby + lockstep server for Magic & Mayhem (1998).
// Accepts mnm-native GUI clients ("Join Multiplayer Game") and headless peers over
// Hybrid TCP control + token-authenticated UDP fast-path (with automatic TCP fallback).

#include "dedicated_server.hpp"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSocketNotifier>
#include <QTimer>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#if !defined(_WIN32)
#include <unistd.h>
#endif

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.setApplicationDescription(
        "Magic & Mayhem standalone dedicated lobby & lockstep server (Hybrid TCP+UDP)");
    parser.addHelpOption();
    parser.addOption({"config", "Load server defaults from JSON config file", "path", ""});
    parser.addOption({"host", "Bind IP address (default 0.0.0.0)", "ip", "0.0.0.0"});
    parser.addOption({"port", "TCP/UDP port (default 27960, 0 for ephemeral)", "port", "27960"});
    parser.addOption({"name", "Lobby game name", "name", "Magic & Mayhem Dedicated"});
    parser.addOption({"map-id", "Map ID (e.g. celtic-forest)", "id", "celtic-forest"});
    parser.addOption({"map-name", "Map display name", "name", "Celtic Forest"});
    parser.addOption({"max-players", "Max human slots (2..8)", "n", "8"});
    parser.addOption({"ai", "AI filler wizards (0..7)", "n", "0"});
    parser.addOption({"teams", "ffa or teams (2v2/4v4)", "mode", "ffa"});
    parser.addOption({"sp1", "Enable UK SP1 balance ruleset"});
    parser.addOption({"seed", "Initial battle RNG seed", "seed", "2026"});
    parser.addOption({"discovery-port", "LAN UDP beacon port (0 disables)", "port", "27961"});
    parser.addOption({"inactivity-ms", "Peer inactivity timeout ms (0 disables)", "ms", "15000"});
    parser.addOption({"upnp", "Attempt automatic UPnP IGD / NAT-PMP port mapping"});
    parser.addOption({"relay", "Optional NAT relay server host[:port] (default port 27962)", "addr", ""});
    parser.addOption({"room-code", "Optional preferred room code when using --relay", "code", ""});
    parser.addOption({"tls-cert", "Optional PEM certificate file to enable TLS 1.2+ on TCP control", "path", ""});
    parser.addOption({"tls-key", "Optional PEM private key file (required with --tls-cert)", "path", ""});
    parser.addOption({"relay-tls", "Use TLS when connecting to --relay"});
    parser.addOption({"relay-ca-cert", "Optional PEM CA certificate for verifying --relay TLS", "path", ""});
    parser.addOption({"relay-insecure-tls", "Allow self-signed TLS certificate on --relay"});
    parser.addOption({"password", "Require a room password to join or spectate", "secret", ""});
    parser.addOption({"bans-file", "Persistent JSON file for banned IP addresses", "path", ""});
    parser.addOption({"status-port", "Enable HTTP/JSON status endpoint on port (0=ephemeral)", "port", ""});
    parser.addOption({"status-host", "HTTP status endpoint bind IP (default 127.0.0.1)", "ip", "127.0.0.1"});
    parser.addOption({"wan-latency-ms", "Simulated WAN one-way latency ms", "ms", "0"});
    parser.addOption({"wan-jitter-ms", "Simulated WAN +/- jitter ms", "ms", "0"});
    parser.addOption({"wan-udp-loss-pct", "Simulated WAN UDP packet loss %", "pct", "0"});
    parser.addOption({"wan-udp-reorder-pct", "Simulated WAN UDP reorder %", "pct", "0"});
    parser.addOption({"admin-stdin", "Enable interactive admin console commands on stdin"});
    parser.addOption({"timeout-ms", "Auto-exit timeout ms (0 runs persistently)", "ms", "0"});
    parser.process(app);

    mnm::net::DedicatedServerConfig cfg;
    const QString configPath = parser.value("config").trimmed();
    if (!configPath.isEmpty()) {
        QString cfgErr;
        if (!mnm::net::loadDedicatedServerConfigFromJson(configPath, cfg, &cfgErr)) {
            std::cerr << "Failed to load --config: " << cfgErr.toStdString() << "\n";
            return 2;
        }
    }
    if (parser.isSet("host")) {
        const QString hostStr = parser.value("host").trimmed();
        if (hostStr == QStringLiteral("0.0.0.0") || hostStr.isEmpty()) {
            cfg.bindAddress = QHostAddress::AnyIPv4;
        } else {
            QHostAddress parsed(hostStr);
            cfg.bindAddress = parsed.isNull() ? QHostAddress::AnyIPv4 : parsed;
        }
    }
    if (parser.isSet("port")) {
        cfg.port = static_cast<std::uint16_t>(parser.value("port").toUInt());
    }
    if (parser.isSet("name")) {
        cfg.gameName = parser.value("name");
    }
    if (parser.isSet("map-id")) {
        cfg.mapId = parser.value("map-id");
    }
    if (parser.isSet("map-name")) {
        cfg.mapName = parser.value("map-name");
    }
    if (parser.isSet("max-players")) {
        cfg.maxPlayers =
            static_cast<std::uint8_t>(std::clamp(parser.value("max-players").toInt(), 2, 8));
    }
    if (parser.isSet("ai")) {
        cfg.aiFillers = std::clamp(parser.value("ai").toInt(), 0, 7);
    }
    if (parser.isSet("teams")) {
        const QString teamsLower = parser.value("teams").toLower();
        cfg.teamMode = (teamsLower == QStringLiteral("2v2") ||
                        teamsLower == QStringLiteral("4v4") ||
                        teamsLower == QStringLiteral("teams"))
                           ? 1
                           : 0;
    }
    if (parser.isSet("sp1")) {
        cfg.sp1Balance = true;
    }
    if (parser.isSet("seed")) {
        cfg.initialSeed = std::max<std::uint32_t>(1u, parser.value("seed").toUInt());
    }
    if (parser.isSet("discovery-port")) {
        cfg.lanDiscoveryPort = static_cast<std::uint16_t>(parser.value("discovery-port").toUInt());
    }
    if (parser.isSet("inactivity-ms")) {
        cfg.inactivityTimeoutMs = parser.value("inactivity-ms").toUInt();
    }
    if (parser.isSet("upnp")) {
        cfg.enableUpnp = true;
    }
    if (parser.isSet("relay")) {
        const QString relaySpec = parser.value("relay").trimmed();
        if (!relaySpec.isEmpty()) {
            const int colon = relaySpec.lastIndexOf(QLatin1Char(':'));
            if (colon > 0) {
                cfg.relayHost = relaySpec.left(colon).trimmed();
                const std::uint16_t rp =
                    static_cast<std::uint16_t>(relaySpec.mid(colon + 1).toUInt());
                cfg.relayPort = (rp != 0u) ? rp : mnm::net::kDefaultRelayPort;
            } else {
                cfg.relayHost = relaySpec;
                cfg.relayPort = mnm::net::kDefaultRelayPort;
            }
        }
    }
    if (parser.isSet("room-code")) {
        cfg.preferredRoomCode = parser.value("room-code").trimmed();
    }
    if (parser.isSet("tls-cert")) {
        cfg.tlsServer.certPath = parser.value("tls-cert").trimmed();
    }
    if (parser.isSet("tls-key")) {
        cfg.tlsServer.keyPath = parser.value("tls-key").trimmed();
    }
    if (!cfg.tlsServer.certPath.isEmpty() || !cfg.tlsServer.keyPath.isEmpty()) {
        cfg.tlsServer.enabled = true;
    }
    if (parser.isSet("relay-tls")) {
        cfg.relayTls.enabled = true;
    }
    if (parser.isSet("relay-ca-cert")) {
        cfg.relayTls.caCertPath = parser.value("relay-ca-cert").trimmed();
    }
    if (parser.isSet("relay-insecure-tls")) {
        cfg.relayTls.allowSelfSigned = true;
    }
    if (parser.isSet("password")) {
        cfg.password = parser.value("password").trimmed();
    }
    if (parser.isSet("bans-file")) {
        cfg.bansFilePath = parser.value("bans-file").trimmed();
    }
    if (parser.isSet("status-port")) {
        bool ok = false;
        const uint sp = parser.value("status-port").trimmed().toUInt(&ok);
        if (ok && sp <= 65535u) {
            cfg.statusHttpPort = static_cast<std::uint16_t>(sp);
        }
    }
    if (parser.isSet("status-host")) {
        const QString sh = parser.value("status-host").trimmed();
        if (sh == QStringLiteral("0.0.0.0")) {
            cfg.statusHttpBindAddress = QHostAddress::AnyIPv4;
        } else {
            QHostAddress parsed(sh);
            if (!parsed.isNull()) {
                cfg.statusHttpBindAddress = parsed;
            }
        }
    }

    const std::uint32_t wanLat = parser.value("wan-latency-ms").toUInt();
    const std::uint32_t wanJit = parser.value("wan-jitter-ms").toUInt();
    const double wanLoss = parser.value("wan-udp-loss-pct").toDouble();
    const double wanReord = parser.value("wan-udp-reorder-pct").toDouble();
    if (wanLat > 0u || wanJit > 0u || wanLoss > 0.0 || wanReord > 0.0) {
        cfg.wanImpairment.enabled = true;
        cfg.wanImpairment.baseLatencyMs = wanLat;
        cfg.wanImpairment.jitterMs = wanJit;
        cfg.wanImpairment.udpPacketLossPct = wanLoss;
        cfg.wanImpairment.udpReorderPct = wanReord;
    }

    mnm::net::QtDedicatedLobbyServer server(cfg);
    QObject::connect(&server, &mnm::net::QtDedicatedLobbyServer::logMessage, &app,
                     [](const QString& line) {
                         std::cerr << "[mnm-dedicated-server] " << line.toStdString() << std::endl;
                     });

    std::string err;
    if (!server.start(&err)) {
        std::cerr << "Failed to start mnm-dedicated-server: " << err << "\n";
        return 2;
    }

    std::cout << "READY port=" << server.listenPort()
              << " tls=" << (server.isTlsEnabled() ? 1 : 0)
              << " udp=" << (server.isHybridUdpListening() ? 1 : 0)
              << " discovery=" << cfg.lanDiscoveryPort
              << " status_http=" << server.statusHttpPort() << std::endl;

#if !defined(_WIN32)
    std::unique_ptr<QSocketNotifier> stdinNotifier;
    const bool enableAdminStdin = parser.isSet("admin-stdin") || (::isatty(STDIN_FILENO) != 0);
    if (enableAdminStdin) {
        stdinNotifier = std::make_unique<QSocketNotifier>(STDIN_FILENO, QSocketNotifier::Read);
        QObject::connect(stdinNotifier.get(), &QSocketNotifier::activated, &app, [&]() {
            std::string line;
            if (!std::getline(std::cin, line)) {
                stdinNotifier->setEnabled(false);
                if (parser.isSet("admin-stdin")) {
                    app.quit();
                }
                return;
            }
            const QString qline = QString::fromStdString(line).trimmed();
            if (qline.isEmpty()) {
                return;
            }
            if (qline.compare(QStringLiteral("quit"), Qt::CaseInsensitive) == 0 ||
                qline.compare(QStringLiteral("exit"), Qt::CaseInsensitive) == 0) {
                std::cout << "ADMIN Shutting down server." << std::endl;
                app.quit();
                return;
            }
            const QString reply = server.executeAdminCommand(qline);
            if (!reply.isEmpty()) {
                std::cout << "ADMIN " << reply.toStdString() << std::endl;
            }
        });
    }
#endif

    const int timeoutMs = parser.value("timeout-ms").toInt();
    if (timeoutMs > 0) {
        QTimer::singleShot(timeoutMs, &app, &QCoreApplication::quit);
    }

    const int rc = app.exec();
    QJsonObject report;
    report["role"] = "dedicated_server";
    report["port"] = static_cast<int>(server.listenPort());
    report["matches_started"] = static_cast<qint64>(server.matchesStarted());
    report["rx_packets"] = static_cast<qint64>(server.transport().stats().rxPackets);
    report["tx_packets"] = static_cast<qint64>(server.transport().stats().txPackets);
    report["udp_tx_packets"] = static_cast<qint64>(server.transport().stats().udpTxPackets);
    report["tcp_tx_packets"] = static_cast<qint64>(server.transport().stats().tcpTxPackets);
    report["dropped_injected"] =
        static_cast<qint64>(server.transport().stats().droppedInjectedPackets);
    report["rejected_packets"] = static_cast<qint64>(server.transport().stats().rejectedPackets);
    std::cout << "REPORT "
              << QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Compact)).toStdString()
              << std::endl;
    return rc;
}
