#pragma once

#include <QHostAddress>
#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>

#include <cstdint>
#include <memory>

#ifndef QT_NO_SSL
#include <QSslConfiguration>
#endif

namespace mnm::net {

struct TlsServerConfig {
    bool enabled = false;
    QString certPath;   // PEM certificate (or fullchain) file
    QString keyPath;    // PEM private key file
    QString caCertPath; // Optional extra CA certificate(s) PEM file

    bool isConfigured() const {
        return enabled && !certPath.trimmed().isEmpty() && !keyPath.trimmed().isEmpty();
    }
};

struct TlsClientConfig {
    bool enabled = false;
    QString caCertPath;       // Optional PEM certificate / CA bundle to trust
    bool allowSelfSigned = false; // Allow self-signed / unverified certs (for private LAN servers)
    QString expectedPeerName; // Optional SNI / hostname override for peer verification
};

bool isTlsRuntimeSupported();
bool isSocketEncrypted(const QTcpSocket* socket);

#ifndef QT_NO_SSL
bool loadTlsServerConfiguration(const TlsServerConfig& cfg,
                                QSslConfiguration& out,
                                QString* error = nullptr);
bool loadTlsClientConfiguration(const TlsClientConfig& cfg,
                                QSslConfiguration& out,
                                QString* error = nullptr);
#endif

// QTcpServer subclass that transparently upgrades incoming TCP connections to TLS 1.2+
// when configured with TlsServerConfig, or acts as a plain QTcpServer when disabled.
class TlsTcpServer final : public QTcpServer {
    Q_OBJECT

public:
    explicit TlsTcpServer(QObject* parent = nullptr);

    bool configureTls(const TlsServerConfig& cfg, QString* error = nullptr);
    bool isTlsEnabled() const { return tlsEnabled_; }

Q_SIGNALS:
    void tlsErrorOccurred(const QString& reason);

protected:
    void incomingConnection(qintptr socketDescriptor) override;

private:
    bool tlsEnabled_ = false;
#ifndef QT_NO_SSL
    QSslConfiguration sslConfig_;
#endif
};

// Creates a client socket (QSslSocket when cfg.enabled, else plain QTcpSocket).
// On TLS sockets, callers should initiate connection with connectClientSocket().
std::unique_ptr<QTcpSocket> createClientTcpSocket(const TlsClientConfig& cfg,
                                                  QObject* parent,
                                                  QString* error = nullptr);

// Connects a socket created by createClientTcpSocket(). For TLS sockets, initiates TCP
// connect followed by startClientEncryption(); `onReady` fires on `encrypted` (TLS) or
// `connected` (plain TCP).
void connectClientTcpSocket(QTcpSocket* socket,
                            const TlsClientConfig& cfg,
                            const QHostAddress& address,
                            std::uint16_t port);

} // namespace mnm::net
