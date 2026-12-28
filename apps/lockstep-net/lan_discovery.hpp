#pragma once

#include <QElapsedTimer>
#include <QHostAddress>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUdpSocket>
#include <QVector>

#include <cstdint>
#include <map>
#include <memory>

namespace mnm::net {

inline constexpr std::uint16_t kDefaultLanDiscoveryPort = 27961u;
inline constexpr std::uint32_t kDefaultLanBeaconIntervalMs = 1000u;
inline constexpr std::uint32_t kDefaultLanBrowserExpiryMs = 4500u;

struct LanDiscoveredGame {
    QString id;
    QHostAddress hostAddress;
    std::uint16_t port = 27960u;
    QString gameName;
    QString mapName;
    int currentPlayers = 1;
    int maxPlayers = 4;
    int protocolVersion = 3;
    bool sp1Balance = false;
    bool dedicated = false;
    bool passwordRequired = false;
    bool tlsRequired = false;
    bool inProgress = false;
    bool spectatable = false;
    int rejoinableSlots = 0;
    qint64 lastSeenMs = 0;

    QString displayLabel() const;
};

// Broadcasts lightweight UDP LAN discovery beacons for an active hosted/dedicated lobby
// and responds immediately to browser probe datagrams.
class QtLanDiscoveryBroadcaster final : public QObject {
    Q_OBJECT

public:
    explicit QtLanDiscoveryBroadcaster(QObject* parent = nullptr);
    ~QtLanDiscoveryBroadcaster() override;

    void setBeaconInfo(LanDiscoveredGame info);
    void setBeaconIntervalMs(std::uint32_t intervalMs);

    bool start(std::uint16_t discoveryPort = kDefaultLanDiscoveryPort,
               QString* error = nullptr);
    void stop();

    bool isActive() const { return active_; }
    std::uint16_t discoveryPort() const { return discoveryPort_; }
    void sendBeaconNow(const QHostAddress& target = QHostAddress::Broadcast,
                       std::uint16_t targetPort = 0u);

private Q_SLOTS:
    void onReadyRead();
    void onBeaconTimerTick();

private:
    QByteArray encodeBeaconDatagram() const;

    LanDiscoveredGame info_;
    std::uint16_t discoveryPort_ = kDefaultLanDiscoveryPort;
    std::uint32_t beaconIntervalMs_ = kDefaultLanBeaconIntervalMs;
    bool active_ = false;
    std::unique_ptr<QUdpSocket> socket_;
    QTimer beaconTimer_;
};

// Discovers active LAN lobbies via UDP probes + passive beacon listening.
class QtLanDiscoveryBrowser final : public QObject {
    Q_OBJECT

public:
    explicit QtLanDiscoveryBrowser(QObject* parent = nullptr);
    ~QtLanDiscoveryBrowser() override;

    void setExpiryMs(std::uint32_t expiryMs);

    bool start(std::uint16_t discoveryPort = kDefaultLanDiscoveryPort,
               QString* error = nullptr);
    void stop();

    bool isActive() const { return active_; }
    void sendProbeNow();
    QVector<LanDiscoveredGame> games() const;

Q_SIGNALS:
    void gamesChanged(const QVector<mnm::net::LanDiscoveredGame>& games);

private Q_SLOTS:
    void onReadyRead();
    void onProbeTimerTick();
    void onPruneTimerTick();

private:
    void emitGamesIfChanged(bool force = false);

    std::uint16_t discoveryPort_ = kDefaultLanDiscoveryPort;
    std::uint32_t expiryMs_ = kDefaultLanBrowserExpiryMs;
    bool active_ = false;
    std::unique_ptr<QUdpSocket> socket_;
    QTimer probeTimer_;
    QTimer pruneTimer_;
    QElapsedTimer clock_;
    std::map<QString, LanDiscoveredGame> gamesById_;
};

} // namespace mnm::net
