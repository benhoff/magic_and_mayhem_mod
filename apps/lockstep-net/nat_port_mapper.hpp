#pragma once

#include <QHostAddress>
#include <QObject>
#include <QString>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>

#include <cstdint>
#include <memory>
#include <vector>

namespace mnm::net {

enum class NatMapProtocol : std::uint8_t {
    None = 0,
    UpnpIgd = 1,
    NatPmp = 2,
};

struct NatPortMapResult {
    bool mapped = false;
    NatMapProtocol protocol = NatMapProtocol::None;
    QString externalIp;
    std::uint16_t externalPort = 0;
    std::uint16_t internalPort = 0;
    QString detail;
};

// Pure-Qt6::Network automatic UPnP IGD (SSDP + SOAP) and NAT-PMP (RFC 6886)
// port mapper for zero-config Internet hosting without external dependencies.
class QtNatPortMapper final : public QObject {
    Q_OBJECT

public:
    explicit QtNatPortMapper(QObject* parent = nullptr);
    ~QtNatPortMapper() override;

    void mapTcpAndUdp(std::uint16_t port,
                      QString description = QStringLiteral("Magic & Mayhem Multiplayer"),
                      std::uint32_t leaseSeconds = 3600u);
    void unmapAll();

    const NatPortMapResult& result() const { return result_; }
    bool isMapped() const { return result_.mapped; }

    // Test hooks to verify UPnP IGD and NAT-PMP end-to-end against local mock routers.
    void setSsdpTargetForTests(const QHostAddress& address, std::uint16_t port);
    void setNatPmpGatewayForTests(const QHostAddress& address, std::uint16_t port);
    void setLocalIpOverrideForTests(const QString& localIp);
    void setTimeoutsForTests(std::uint32_t ssdpTimeoutMs, std::uint32_t natPmpTimeoutMs);

    static QString detectLanIpv4();
    static QHostAddress detectDefaultGatewayIpv4();

Q_SIGNALS:
    void mappingSucceeded(const mnm::net::NatPortMapResult& result);
    void mappingFailed(const QString& reason);
    void unmapped();

private Q_SLOTS:
    void onSsdpReadyRead();
    void onSsdpTimeout();
    void onNatPmpReadyRead();
    void onNatPmpTimeout();
    void onLeaseRenewTick();

private:
    enum class UpnpStage : std::uint8_t {
        Idle,
        FetchDescription,
        AddTcp,
        AddUdp,
        GetExternalIp,
    };

    void startUpnpDiscovery();
    void startUpnpHttpRequest(UpnpStage stage,
                              const QString& host,
                              std::uint16_t port,
                              const QByteArray& rawRequest);
    void handleUpnpHttpResponse(const QByteArray& response);
    void sendUpnpDeleteSync(const QString& protocol);

    void startNatPmpDiscovery();
    void sendNatPmpMapRequest(std::uint8_t opcode, std::uint32_t lifetimeSec);

    std::uint16_t targetPort_ = 0;
    QString description_;
    std::uint32_t leaseSeconds_ = 3600u;
    QString localIp_;
    QString localIpOverride_;

    QHostAddress ssdpAddr_{QStringLiteral("239.255.255.250")};
    std::uint16_t ssdpPort_ = 1900u;
    QHostAddress natPmpGatewayOverride_;
    std::uint16_t natPmpPort_ = 5351u;
    std::uint32_t ssdpTimeoutMs_ = 1200u;
    std::uint32_t natPmpTimeoutMs_ = 1200u;

    // Discovered UPnP IGD control endpoint
    QString igdHost_;
    std::uint16_t igdPort_ = 0;
    QString igdControlPath_;
    QString igdServiceType_;
    UpnpStage upnpStage_ = UpnpStage::Idle;
    QByteArray httpRxBuffer_;

    // Active NAT-PMP state
    QHostAddress natPmpGateway_;
    int natPmpStage_ = 0; // 0=idle, 1=pubAddr, 2=mapUdp, 3=mapTcp
    QString natPmpExternalIp_;
    std::uint16_t natPmpMappedPort_ = 0;

    NatPortMapResult result_;
    std::unique_ptr<QUdpSocket> ssdpSocket_;
    std::unique_ptr<QTcpSocket> httpSocket_;
    std::unique_ptr<QUdpSocket> natPmpSocket_;
    QTimer ssdpTimer_;
    QTimer natPmpTimer_;
    QTimer renewTimer_;
};

} // namespace mnm::net
