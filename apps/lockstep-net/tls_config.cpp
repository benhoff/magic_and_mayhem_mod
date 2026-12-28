#include "tls_config.hpp"

#include <QFile>
#include <QStringList>

#ifndef QT_NO_SSL
#include <QSslCertificate>
#include <QSslError>
#include <QSslKey>
#include <QSslSocket>
#endif

namespace mnm::net {

bool isTlsRuntimeSupported() {
#ifndef QT_NO_SSL
    return QSslSocket::supportsSsl();
#else
    return false;
#endif
}

bool isSocketEncrypted(const QTcpSocket* socket) {
#ifndef QT_NO_SSL
    const auto* ssl = qobject_cast<const QSslSocket*>(socket);
    return ssl != nullptr && ssl->isEncrypted();
#else
    (void)socket;
    return false;
#endif
}

#ifndef QT_NO_SSL
namespace {
QSslKey loadPrivateKeyFromPem(const QByteArray& pem) {
    for (const QSsl::KeyAlgorithm alg :
         {QSsl::Rsa, QSsl::Ec, QSsl::Opaque, QSsl::Dsa}) {
        QSslKey key(pem, alg, QSsl::Pem, QSsl::PrivateKey);
        if (!key.isNull()) {
            return key;
        }
    }
    return {};
}
} // namespace

bool loadTlsServerConfiguration(const TlsServerConfig& cfg,
                                QSslConfiguration& out,
                                QString* error) {
    if (!cfg.enabled) {
        return true;
    }
    if (!QSslSocket::supportsSsl()) {
        if (error) {
            *error = QStringLiteral("Qt SSL/TLS backend is unavailable on this system");
        }
        return false;
    }
    if (cfg.certPath.trimmed().isEmpty() || cfg.keyPath.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("TLS enabled but certPath or keyPath is empty");
        }
        return false;
    }

    QFile certFile(cfg.certPath);
    if (!certFile.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("Failed to open TLS certificate '%1': %2")
                         .arg(cfg.certPath, certFile.errorString());
        }
        return false;
    }
    const QList<QSslCertificate> chain =
        QSslCertificate::fromData(certFile.read(256 * 1024), QSsl::Pem);
    if (chain.isEmpty() || chain.front().isNull()) {
        if (error) {
            *error = QStringLiteral("No valid PEM certificate found in '%1'").arg(cfg.certPath);
        }
        return false;
    }

    QFile keyFile(cfg.keyPath);
    if (!keyFile.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("Failed to open TLS private key '%1': %2")
                         .arg(cfg.keyPath, keyFile.errorString());
        }
        return false;
    }
    const QSslKey key = loadPrivateKeyFromPem(keyFile.read(128 * 1024));
    if (key.isNull()) {
        if (error) {
            *error = QStringLiteral("No valid PEM private key found in '%1'").arg(cfg.keyPath);
        }
        return false;
    }

    QSslConfiguration sslCfg = QSslConfiguration::defaultConfiguration();
    sslCfg.setProtocol(QSsl::TlsV1_2OrLater);
    sslCfg.setLocalCertificateChain(chain);
    sslCfg.setPrivateKey(key);
    sslCfg.setPeerVerifyMode(QSslSocket::VerifyNone);

    if (!cfg.caCertPath.trimmed().isEmpty()) {
        QFile caFile(cfg.caCertPath);
        if (!caFile.open(QIODevice::ReadOnly)) {
            if (error) {
                *error = QStringLiteral("Failed to open TLS CA file '%1': %2")
                             .arg(cfg.caCertPath, caFile.errorString());
            }
            return false;
        }
        const QList<QSslCertificate> cas =
            QSslCertificate::fromData(caFile.read(512 * 1024), QSsl::Pem);
        if (cas.isEmpty()) {
            if (error) {
                *error = QStringLiteral("No valid PEM CA certificates found in '%1'")
                             .arg(cfg.caCertPath);
            }
            return false;
        }
        sslCfg.setCaCertificates(cas);
    }

    out = std::move(sslCfg);
    return true;
}

bool loadTlsClientConfiguration(const TlsClientConfig& cfg,
                                QSslConfiguration& out,
                                QString* error) {
    if (!cfg.enabled) {
        return true;
    }
    if (!QSslSocket::supportsSsl()) {
        if (error) {
            *error = QStringLiteral("Qt SSL/TLS backend is unavailable on this system");
        }
        return false;
    }
    QSslConfiguration sslCfg = QSslConfiguration::defaultConfiguration();
    sslCfg.setProtocol(QSsl::TlsV1_2OrLater);
    sslCfg.setPeerVerifyMode(cfg.allowSelfSigned ? QSslSocket::QueryPeer : QSslSocket::VerifyPeer);
    if (!cfg.caCertPath.trimmed().isEmpty()) {
        QFile caFile(cfg.caCertPath);
        if (!caFile.open(QIODevice::ReadOnly)) {
            if (error) {
                *error = QStringLiteral("Failed to open TLS CA file '%1': %2")
                             .arg(cfg.caCertPath, caFile.errorString());
            }
            return false;
        }
        const QList<QSslCertificate> cas =
            QSslCertificate::fromData(caFile.read(512 * 1024), QSsl::Pem);
        if (cas.isEmpty()) {
            if (error) {
                *error = QStringLiteral("No valid PEM CA certificates found in '%1'")
                             .arg(cfg.caCertPath);
            }
            return false;
        }
        sslCfg.setCaCertificates(cas);
    }
    out = std::move(sslCfg);
    return true;
}
#endif

TlsTcpServer::TlsTcpServer(QObject* parent) : QTcpServer(parent) {}

bool TlsTcpServer::configureTls(const TlsServerConfig& cfg, QString* error) {
    if (!cfg.enabled) {
        tlsEnabled_ = false;
        return true;
    }
#ifndef QT_NO_SSL
    QSslConfiguration loaded;
    if (!loadTlsServerConfiguration(cfg, loaded, error)) {
        tlsEnabled_ = false;
        return false;
    }
    sslConfig_ = std::move(loaded);
    tlsEnabled_ = true;
    return true;
#else
    if (error) {
        *error = QStringLiteral("Built without Qt SSL/TLS support");
    }
    tlsEnabled_ = false;
    return false;
#endif
}

void TlsTcpServer::incomingConnection(qintptr socketDescriptor) {
    if (!tlsEnabled_) {
        QTcpServer::incomingConnection(socketDescriptor);
        return;
    }
#ifndef QT_NO_SSL
    auto* sslSock = new QSslSocket(this);
    if (!sslSock->setSocketDescriptor(socketDescriptor)) {
        delete sslSock;
        return;
    }
    sslSock->setSslConfiguration(sslConfig_);
    connect(sslSock, &QSslSocket::sslErrors, this, [this](const QList<QSslError>& errs) {
        QStringList parts;
        for (const auto& e : errs) {
            parts << e.errorString();
        }
        Q_EMIT tlsErrorOccurred(parts.join(QStringLiteral("; ")));
    });
    sslSock->startServerEncryption();
    addPendingConnection(sslSock);
#else
    QTcpServer::incomingConnection(socketDescriptor);
#endif
}

std::unique_ptr<QTcpSocket> createClientTcpSocket(const TlsClientConfig& cfg,
                                                  QObject* parent,
                                                  QString* error) {
    if (!cfg.enabled) {
        return std::make_unique<QTcpSocket>(parent);
    }
#ifndef QT_NO_SSL
    QSslConfiguration sslCfg;
    if (!loadTlsClientConfiguration(cfg, sslCfg, error)) {
        return nullptr;
    }
    auto sslSock = std::make_unique<QSslSocket>(parent);
    sslSock->setSslConfiguration(sslCfg);
    if (!cfg.expectedPeerName.trimmed().isEmpty()) {
        sslSock->setPeerVerifyName(cfg.expectedPeerName.trimmed());
    }
    if (cfg.allowSelfSigned) {
        QSslSocket* raw = sslSock.get();
        QObject::connect(raw, &QSslSocket::sslErrors, raw,
                         [raw](const QList<QSslError>&) { raw->ignoreSslErrors(); });
    }
    return sslSock;
#else
    if (error) {
        *error = QStringLiteral("Built without Qt SSL/TLS support");
    }
    return nullptr;
#endif
}

void connectClientTcpSocket(QTcpSocket* socket,
                            const TlsClientConfig& cfg,
                            const QHostAddress& address,
                            std::uint16_t port) {
    if (!socket) {
        return;
    }
#ifndef QT_NO_SSL
    if (cfg.enabled) {
        if (auto* sslSock = qobject_cast<QSslSocket*>(socket)) {
            if (!cfg.expectedPeerName.trimmed().isEmpty()) {
                sslSock->setPeerVerifyName(cfg.expectedPeerName.trimmed());
            } else {
                sslSock->setPeerVerifyName(address.toString());
            }
            QObject::connect(sslSock, &QTcpSocket::connected, sslSock, [sslSock]() {
                sslSock->startClientEncryption();
            });
            sslSock->connectToHost(address, port);
            return;
        }
    }
#else
    (void)cfg;
#endif
    socket->connectToHost(address, port);
}

} // namespace mnm::net
