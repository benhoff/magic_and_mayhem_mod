// Lightweight standalone NAT-traversal room-code relay server for Magic & Mayhem (1998).
// Enables zero-port-forward Internet play behind strict CGNAT/firewalls using short room codes.

#include "relay_server.hpp"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QHostAddress>
#include <QTimer>

#include <cstdint>
#include <iostream>

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.setApplicationDescription(
        "Magic & Mayhem NAT relay & room-code matchmaking server");
    parser.addHelpOption();
    parser.addOption({"host", "Bind IP address (default 0.0.0.0)", "ip", "0.0.0.0"});
    parser.addOption({"port", "TCP listen port (default 27962, 0 for ephemeral)", "port", "27962"});
    parser.addOption({"timeout-ms", "Auto-exit timeout ms (0 runs persistently)", "ms", "0"});
    parser.process(app);

    const QString hostStr = parser.value("host").trimmed();
    QHostAddress bindAddr = QHostAddress::AnyIPv4;
    if (!hostStr.isEmpty() && hostStr != QStringLiteral("0.0.0.0")) {
        QHostAddress parsed(hostStr);
        if (!parsed.isNull()) {
            bindAddr = parsed;
        }
    }
    const auto port = static_cast<std::uint16_t>(parser.value("port").toUInt());

    mnm::net::QtNatRelayServer relay;
    QObject::connect(&relay, &mnm::net::QtNatRelayServer::logMessage, &app,
                     [](const QString& line) {
                         std::cerr << "[mnm-relay-server] " << line.toStdString() << std::endl;
                     });

    QString err;
    if (!relay.startListening(bindAddr, port, &err)) {
        std::cerr << "Failed to start mnm-relay-server: " << err.toStdString() << "\n";
        return 2;
    }

    std::cout << "READY port=" << relay.listenPort() << std::endl;
    const int timeoutMs = parser.value("timeout-ms").toInt();
    if (timeoutMs > 0) {
        QTimer::singleShot(timeoutMs, &app, &QCoreApplication::quit);
    }
    return app.exec();
}
