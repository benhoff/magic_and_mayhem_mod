#include "nat_port_mapper.hpp"

#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QUrl>
#include <QXmlStreamReader>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace mnm::net {

namespace {

template <typename SockT>
void retireSocket(std::unique_ptr<SockT>& sock, QObject* receiver) {
    if (!sock) {
        return;
    }
    sock->disconnect(receiver);
    sock->close();
    sock.release()->deleteLater();
}

QByteArray buildUpnpSoapRequest(const QString& host,
                                std::uint16_t port,
                                const QString& controlPath,
                                const QString& serviceType,
                                const QString& action,
                                const QString& bodyXml) {
    const QByteArray soapBody =
        QStringLiteral(
            "<?xml version=\"1.0\"?>"
            "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
            "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
            "<s:Body>"
            "<u:%1 xmlns:u=\"%2\">%3</u:%1>"
            "</s:Body>"
            "</s:Envelope>")
            .arg(action, serviceType, bodyXml)
            .toUtf8();
    const QString path = controlPath.startsWith(QLatin1Char('/'))
                             ? controlPath
                             : (QStringLiteral("/") + controlPath);
    const QByteArray hdr =
        QStringLiteral(
            "POST %1 HTTP/1.1\r\n"
            "HOST: %2:%3\r\n"
            "CONTENT-TYPE: text/xml; charset=\"utf-8\"\r\n"
            "CONTENT-LENGTH: %4\r\n"
            "SOAPACTION: \"%5#%6\"\r\n"
            "CONNECTION: close\r\n\r\n")
            .arg(path, host)
            .arg(port)
            .arg(soapBody.size())
            .arg(serviceType, action)
            .toUtf8();
    return hdr + soapBody;
}

QString xmlLocalName(QStringView raw) {
    const QString s = raw.toString();
    const int colon = s.lastIndexOf(QLatin1Char(':'));
    return (colon >= 0) ? s.mid(colon + 1) : s;
}

QString extractXmlTagValue(const QByteArray& xmlBytes, const QString& tagName) {
    QXmlStreamReader xml(xmlBytes);
    xml.setNamespaceProcessing(false);
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() &&
            xmlLocalName(xml.name()).compare(tagName, Qt::CaseInsensitive) == 0) {
            return xml.readElementText().trimmed();
        }
    }
    return {};
}

bool parseIgdServiceControlUrl(const QByteArray& xmlBytes,
                               QString& outServiceType,
                               QString& outControlUrl) {
    QXmlStreamReader xml(xmlBytes);
    xml.setNamespaceProcessing(false);
    bool inService = false;
    QString curType;
    QString curControl;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            const QString name = xmlLocalName(xml.name());
            if (name == QStringLiteral("service")) {
                inService = true;
                curType.clear();
                curControl.clear();
            } else if (inService && name == QStringLiteral("serviceType")) {
                curType = xml.readElementText().trimmed();
            } else if (inService && name == QStringLiteral("controlURL")) {
                curControl = xml.readElementText().trimmed();
            }
        } else if (xml.isEndElement() && xmlLocalName(xml.name()) == QStringLiteral("service")) {
            inService = false;
            if ((curType.contains(QStringLiteral("WANIPConnection"), Qt::CaseInsensitive) ||
                 curType.contains(QStringLiteral("WANPPPConnection"), Qt::CaseInsensitive)) &&
                !curControl.isEmpty()) {
                outServiceType = curType;
                outControlUrl = curControl;
                return true;
            }
        }
    }
    return false;
}

bool httpStatusOk(const QByteArray& response) {
    const int eol = response.indexOf("\r\n");
    const QByteArray statusLine = (eol > 0) ? response.left(eol) : response.left(64);
    return statusLine.contains(" 200 ");
}

QByteArray httpBodyBytes(const QByteArray& response) {
    const int sep = response.indexOf("\r\n\r\n");
    return (sep >= 0) ? response.mid(sep + 4) : response;
}

} // namespace

QtNatPortMapper::QtNatPortMapper(QObject* parent) : QObject(parent) {
    ssdpTimer_.setSingleShot(true);
    natPmpTimer_.setSingleShot(true);
    connect(&ssdpTimer_, &QTimer::timeout, this, &QtNatPortMapper::onSsdpTimeout);
    connect(&natPmpTimer_, &QTimer::timeout, this, &QtNatPortMapper::onNatPmpTimeout);
    connect(&renewTimer_, &QTimer::timeout, this, &QtNatPortMapper::onLeaseRenewTick);
}

QtNatPortMapper::~QtNatPortMapper() {
    unmapAll();
}

QString QtNatPortMapper::detectLanIpv4() {
    for (const QHostAddress& addr : QNetworkInterface::allAddresses()) {
        if (addr.protocol() == QAbstractSocket::IPv4Protocol && !addr.isLoopback()) {
            return addr.toString();
        }
    }
    return QStringLiteral("127.0.0.1");
}

QHostAddress QtNatPortMapper::detectDefaultGatewayIpv4() {
#if defined(Q_OS_LINUX)
    std::ifstream in("/proc/net/route");
    std::string line;
    if (std::getline(in, line)) {
        while (std::getline(in, line)) {
            std::istringstream iss(line);
            std::string iface, destHex, gwHex;
            if (iss >> iface >> destHex >> gwHex) {
                if (destHex == "00000000" && gwHex != "00000000") {
                    unsigned long gwLe = 0;
                    try {
                        gwLe = std::stoul(gwHex, nullptr, 16);
                    } catch (...) {
                        continue;
                    }
                    const std::uint32_t a = (gwLe & 0xffu);
                    const std::uint32_t b = ((gwLe >> 8u) & 0xffu);
                    const std::uint32_t c = ((gwLe >> 16u) & 0xffu);
                    const std::uint32_t d = ((gwLe >> 24u) & 0xffu);
                    return QHostAddress(QStringLiteral("%1.%2.%3.%4").arg(a).arg(b).arg(c).arg(d));
                }
            }
        }
    }
#endif
    // Fallback: derive .1 gateway on the detected LAN /24 subnet.
    const QHostAddress lan(detectLanIpv4());
    bool ok = false;
    const quint32 ipv4 = lan.toIPv4Address(&ok);
    if (ok && !lan.isLoopback()) {
        return QHostAddress((ipv4 & 0xffffff00u) | 1u);
    }
    return QHostAddress{};
}

void QtNatPortMapper::setSsdpTargetForTests(const QHostAddress& address, std::uint16_t port) {
    ssdpAddr_ = address;
    ssdpPort_ = port;
}

void QtNatPortMapper::setNatPmpGatewayForTests(const QHostAddress& address, std::uint16_t port) {
    natPmpGatewayOverride_ = address;
    natPmpPort_ = port;
}

void QtNatPortMapper::setLocalIpOverrideForTests(const QString& localIp) {
    localIpOverride_ = localIp;
}

void QtNatPortMapper::setTimeoutsForTests(std::uint32_t ssdpTimeoutMs,
                                          std::uint32_t natPmpTimeoutMs) {
    ssdpTimeoutMs_ = std::max<std::uint32_t>(50u, ssdpTimeoutMs);
    natPmpTimeoutMs_ = std::max<std::uint32_t>(50u, natPmpTimeoutMs);
}

void QtNatPortMapper::mapTcpAndUdp(std::uint16_t port,
                                   QString description,
                                   std::uint32_t leaseSeconds) {
    unmapAll();
    if (port == 0u) {
        Q_EMIT mappingFailed(QStringLiteral("Cannot map port 0"));
        return;
    }
    targetPort_ = port;
    description_ = description.trimmed().isEmpty() ? QStringLiteral("Magic & Mayhem Multiplayer")
                                                 : description.trimmed();
    leaseSeconds_ = std::clamp<std::uint32_t>(leaseSeconds, 300u, 86400u);
    localIp_ = localIpOverride_.isEmpty() ? detectLanIpv4() : localIpOverride_;
    result_ = NatPortMapResult{};
    igdHost_.clear();
    igdPort_ = 0;
    igdControlPath_.clear();
    igdServiceType_.clear();
    upnpStage_ = UpnpStage::Idle;
    natPmpStage_ = 0;

    startUpnpDiscovery();
}

void QtNatPortMapper::unmapAll() {
    ssdpTimer_.stop();
    natPmpTimer_.stop();
    renewTimer_.stop();
    if (ssdpSocket_) {
        retireSocket(ssdpSocket_, this);
    }
    if (httpSocket_) {
        httpSocket_->disconnect(this);
        httpSocket_->abort();
        httpSocket_.release()->deleteLater();
    }
    const bool wasMapped = result_.mapped;
    if (wasMapped) {
        if (result_.protocol == NatMapProtocol::UpnpIgd && !igdHost_.isEmpty() &&
            igdPort_ != 0u && !igdControlPath_.isEmpty() && !igdServiceType_.isEmpty()) {
            sendUpnpDeleteSync(QStringLiteral("TCP"));
            sendUpnpDeleteSync(QStringLiteral("UDP"));
        } else if (result_.protocol == NatMapProtocol::NatPmp && !natPmpGateway_.isNull()) {
            QUdpSocket sock;
            if (sock.bind(QHostAddress::AnyIPv4, 0)) {
                auto sendUnmap = [&](std::uint8_t op) {
                    QByteArray req(12, '\0');
                    req[0] = 0;
                    req[1] = static_cast<char>(op);
                    req[4] = static_cast<char>((targetPort_ >> 8u) & 0xffu);
                    req[5] = static_cast<char>(targetPort_ & 0xffu);
                    req[6] = 0;
                    req[7] = 0;
                    // Lifetime = 0 deletes the NAT-PMP mapping per RFC 6886.
                    (void)sock.writeDatagram(req, natPmpGateway_, natPmpPort_);
                };
                sendUnmap(1u); // UDP
                sendUnmap(2u); // TCP
            }
        }
    }
        if (natPmpSocket_) {
            retireSocket(natPmpSocket_, this);
        }
        result_ = NatPortMapResult{};
    upnpStage_ = UpnpStage::Idle;
    natPmpStage_ = 0;
    if (wasMapped) {
        Q_EMIT unmapped();
    }
}

void QtNatPortMapper::startUpnpDiscovery() {
    ssdpSocket_ = std::make_unique<QUdpSocket>(this);
    connect(ssdpSocket_.get(), &QUdpSocket::readyRead, this, &QtNatPortMapper::onSsdpReadyRead);
    if (!ssdpSocket_->bind(QHostAddress::AnyIPv4, 0)) {
        ssdpSocket_.reset();
        startNatPmpDiscovery();
        return;
    }
    auto sendSearch = [&](const char* st) {
        const QByteArray msg =
            QStringLiteral(
                "M-SEARCH * HTTP/1.1\r\n"
                "HOST: 239.255.255.250:1900\r\n"
                "MAN: \"ssdp:discover\"\r\n"
                "MX: 1\r\n"
                "ST: %1\r\n\r\n")
                .arg(QString::fromLatin1(st))
                .toUtf8();
        (void)ssdpSocket_->writeDatagram(msg, ssdpAddr_, ssdpPort_);
    };
    sendSearch("urn:schemas-upnp-org:service:WANIPConnection:1");
    sendSearch("urn:schemas-upnp-org:device:InternetGatewayDevice:1");
    ssdpTimer_.start(static_cast<int>(ssdpTimeoutMs_));
}

void QtNatPortMapper::onSsdpReadyRead() {
    while (ssdpSocket_ && ssdpSocket_->hasPendingDatagrams()) {
        const QNetworkDatagram dg = ssdpSocket_->receiveDatagram(2048);
        if (!dg.isValid() || upnpStage_ != UpnpStage::Idle) {
            continue;
        }
        const QString reply = QString::fromLatin1(dg.data());
        QString location;
        for (const QString& rawLine : reply.split(QLatin1Char('\n'))) {
            const QString line = rawLine.trimmed();
            if (line.startsWith(QStringLiteral("LOCATION:"), Qt::CaseInsensitive)) {
                location = line.mid(9).trimmed();
                break;
            }
        }
        if (location.isEmpty()) {
            continue;
        }
        const QUrl url(location);
        if (!url.isValid() || url.host().isEmpty()) {
            continue;
        }
        ssdpTimer_.stop();
        retireSocket(ssdpSocket_, this);

        igdHost_ = url.host();
        igdPort_ = static_cast<std::uint16_t>(url.port(80));
        const QString descPath = url.path().isEmpty() ? QStringLiteral("/") : url.path();
        const QByteArray req =
            QStringLiteral(
                "GET %1 HTTP/1.1\r\n"
                "HOST: %2:%3\r\n"
                "CONNECTION: close\r\n\r\n")
                .arg(descPath, igdHost_)
                .arg(igdPort_)
                .toUtf8();
        startUpnpHttpRequest(UpnpStage::FetchDescription, igdHost_, igdPort_, req);
        return;
    }
}

void QtNatPortMapper::onSsdpTimeout() {
    if (ssdpSocket_) {
        retireSocket(ssdpSocket_, this);
    }
    if (upnpStage_ == UpnpStage::Idle) {
        startNatPmpDiscovery();
    }
}

void QtNatPortMapper::startUpnpHttpRequest(UpnpStage stage,
                                           const QString& host,
                                           std::uint16_t port,
                                           const QByteArray& rawRequest) {
    upnpStage_ = stage;
    httpRxBuffer_.clear();
    if (httpSocket_) {
        httpSocket_->disconnect(this);
        httpSocket_->abort();
        httpSocket_.release()->deleteLater();
    }
    httpSocket_ = std::make_unique<QTcpSocket>(this);
    connect(httpSocket_.get(), &QTcpSocket::connected, this, [this, rawRequest]() {
        if (httpSocket_) {
            (void)httpSocket_->write(rawRequest);
            httpSocket_->flush();
        }
    });
    connect(httpSocket_.get(), &QTcpSocket::readyRead, this, [this]() {
        if (httpSocket_ && httpRxBuffer_.size() < 262144) {
            httpRxBuffer_.append(httpSocket_->readAll());
        }
    });
    connect(httpSocket_.get(), &QTcpSocket::disconnected, this, [this]() {
        const QByteArray resp = httpRxBuffer_;
        httpRxBuffer_.clear();
        if (httpSocket_) {
            httpSocket_->disconnect(this);
            httpSocket_.release()->deleteLater();
        }
        handleUpnpHttpResponse(resp);
    });
    connect(httpSocket_.get(), &QTcpSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError err) {
                if (err == QAbstractSocket::RemoteHostClosedError) {
                    return;
                }
                if (httpSocket_) {
                    httpSocket_->disconnect(this);
                    httpSocket_->abort();
                    httpSocket_.release()->deleteLater();
                }
                upnpStage_ = UpnpStage::Idle;
                startNatPmpDiscovery();
            });
    httpSocket_->connectToHost(host, port);
}

void QtNatPortMapper::handleUpnpHttpResponse(const QByteArray& response) {
    const UpnpStage stage = upnpStage_;
    if (stage == UpnpStage::Idle) {
        return;
    }
    const QByteArray body = httpBodyBytes(response);
    if (stage == UpnpStage::FetchDescription) {
        if (!httpStatusOk(response) ||
            !parseIgdServiceControlUrl(body, igdServiceType_, igdControlPath_)) {
            upnpStage_ = UpnpStage::Idle;
            startNatPmpDiscovery();
            return;
        }
        if (igdControlPath_.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)) {
            const QUrl cu(igdControlPath_);
            if (cu.isValid() && !cu.host().isEmpty()) {
                igdHost_ = cu.host();
                igdPort_ = static_cast<std::uint16_t>(cu.port(igdPort_));
                igdControlPath_ = cu.path();
            }
        }
        const QString addBody =
            QStringLiteral(
                "<NewRemoteHost></NewRemoteHost>"
                "<NewExternalPort>%1</NewExternalPort>"
                "<NewProtocol>TCP</NewProtocol>"
                "<NewInternalPort>%1</NewInternalPort>"
                "<NewInternalClient>%2</NewInternalClient>"
                "<NewEnabled>1</NewEnabled>"
                "<NewPortMappingDescription>%3</NewPortMappingDescription>"
                "<NewLeaseDuration>%4</NewLeaseDuration>")
                .arg(targetPort_)
                .arg(localIp_, description_)
                .arg(leaseSeconds_);
        startUpnpHttpRequest(
            UpnpStage::AddTcp, igdHost_, igdPort_,
            buildUpnpSoapRequest(igdHost_, igdPort_, igdControlPath_, igdServiceType_,
                                 QStringLiteral("AddPortMapping"), addBody));
        return;
    }
    if (stage == UpnpStage::AddTcp) {
        if (!httpStatusOk(response)) {
            upnpStage_ = UpnpStage::Idle;
            startNatPmpDiscovery();
            return;
        }
        const QString addBody =
            QStringLiteral(
                "<NewRemoteHost></NewRemoteHost>"
                "<NewExternalPort>%1</NewExternalPort>"
                "<NewProtocol>UDP</NewProtocol>"
                "<NewInternalPort>%1</NewInternalPort>"
                "<NewInternalClient>%2</NewInternalClient>"
                "<NewEnabled>1</NewEnabled>"
                "<NewPortMappingDescription>%3</NewPortMappingDescription>"
                "<NewLeaseDuration>%4</NewLeaseDuration>")
                .arg(targetPort_)
                .arg(localIp_, description_)
                .arg(leaseSeconds_);
        startUpnpHttpRequest(
            UpnpStage::AddUdp, igdHost_, igdPort_,
            buildUpnpSoapRequest(igdHost_, igdPort_, igdControlPath_, igdServiceType_,
                                 QStringLiteral("AddPortMapping"), addBody));
        return;
    }
    if (stage == UpnpStage::AddUdp) {
        if (!httpStatusOk(response)) {
            upnpStage_ = UpnpStage::Idle;
            startNatPmpDiscovery();
            return;
        }
        startUpnpHttpRequest(
            UpnpStage::GetExternalIp, igdHost_, igdPort_,
            buildUpnpSoapRequest(igdHost_, igdPort_, igdControlPath_, igdServiceType_,
                                 QStringLiteral("GetExternalIPAddress"), QString{}));
        return;
    }
    if (stage == UpnpStage::GetExternalIp) {
        upnpStage_ = UpnpStage::Idle;
        const QString extIp = extractXmlTagValue(body, QStringLiteral("NewExternalIPAddress"));
        result_.mapped = true;
        result_.protocol = NatMapProtocol::UpnpIgd;
        result_.externalIp = extIp;
        result_.externalPort = targetPort_;
        result_.internalPort = targetPort_;
        result_.detail = extIp.isEmpty()
                             ? QStringLiteral("UPnP mapped TCP/UDP %1").arg(targetPort_)
                             : QStringLiteral("UPnP mapped %1:%2 (TCP+UDP)")
                                   .arg(extIp)
                                   .arg(targetPort_);
        renewTimer_.start(static_cast<int>(std::max<std::uint32_t>(60u, leaseSeconds_ / 2u) * 1000u));
        Q_EMIT mappingSucceeded(result_);
    }
}

void QtNatPortMapper::sendUpnpDeleteSync(const QString& protocol) {
    QTcpSocket sock;
    sock.connectToHost(igdHost_, igdPort_);
    if (!sock.waitForConnected(250)) {
        return;
    }
    const QString delBody =
        QStringLiteral(
            "<NewRemoteHost></NewRemoteHost>"
            "<NewExternalPort>%1</NewExternalPort>"
            "<NewProtocol>%2</NewProtocol>")
            .arg(targetPort_)
            .arg(protocol);
    const QByteArray req = buildUpnpSoapRequest(igdHost_, igdPort_, igdControlPath_,
                                                igdServiceType_,
                                                QStringLiteral("DeletePortMapping"), delBody);
    (void)sock.write(req);
    sock.flush();
    (void)sock.waitForBytesWritten(250);
    (void)sock.waitForReadyRead(250);
    sock.close();
}

void QtNatPortMapper::startNatPmpDiscovery() {
    natPmpGateway_ = natPmpGatewayOverride_.isNull() ? detectDefaultGatewayIpv4()
                                                     : natPmpGatewayOverride_;
    if (natPmpGateway_.isNull()) {
        Q_EMIT mappingFailed(QStringLiteral("No UPnP IGD or NAT-PMP gateway detected"));
        return;
    }
    natPmpSocket_ = std::make_unique<QUdpSocket>(this);
    connect(natPmpSocket_.get(), &QUdpSocket::readyRead, this,
            &QtNatPortMapper::onNatPmpReadyRead);
    if (!natPmpSocket_->bind(QHostAddress::AnyIPv4, 0)) {
        natPmpSocket_.reset();
        Q_EMIT mappingFailed(QStringLiteral("Failed to bind NAT-PMP UDP socket"));
        return;
    }
    natPmpStage_ = 1;
    natPmpExternalIp_.clear();
    natPmpMappedPort_ = targetPort_;
    const QByteArray pubReq("\x00\x00", 2);
    (void)natPmpSocket_->writeDatagram(pubReq, natPmpGateway_, natPmpPort_);
    natPmpTimer_.start(static_cast<int>(natPmpTimeoutMs_));
}

void QtNatPortMapper::sendNatPmpMapRequest(std::uint8_t opcode, std::uint32_t lifetimeSec) {
    if (!natPmpSocket_) {
        return;
    }
    QByteArray req(12, '\0');
    req[0] = 0;
    req[1] = static_cast<char>(opcode);
    req[4] = static_cast<char>((targetPort_ >> 8u) & 0xffu);
    req[5] = static_cast<char>(targetPort_ & 0xffu);
    req[6] = static_cast<char>((targetPort_ >> 8u) & 0xffu);
    req[7] = static_cast<char>(targetPort_ & 0xffu);
    req[8] = static_cast<char>((lifetimeSec >> 24u) & 0xffu);
    req[9] = static_cast<char>((lifetimeSec >> 16u) & 0xffu);
    req[10] = static_cast<char>((lifetimeSec >> 8u) & 0xffu);
    req[11] = static_cast<char>(lifetimeSec & 0xffu);
    (void)natPmpSocket_->writeDatagram(req, natPmpGateway_, natPmpPort_);
    natPmpTimer_.start(static_cast<int>(natPmpTimeoutMs_));
}

void QtNatPortMapper::onNatPmpReadyRead() {
    while (natPmpSocket_ && natPmpSocket_->hasPendingDatagrams()) {
        const QNetworkDatagram dg = natPmpSocket_->receiveDatagram(64);
        if (!dg.isValid()) {
            continue;
        }
        const QByteArray d = dg.data();
        if (natPmpStage_ == 1 && d.size() >= 12 &&
            static_cast<std::uint8_t>(d[0]) == 0u &&
            static_cast<std::uint8_t>(d[1]) == 128u) {
            const std::uint16_t resCode =
                (static_cast<std::uint16_t>(static_cast<std::uint8_t>(d[2])) << 8u) |
                static_cast<std::uint16_t>(static_cast<std::uint8_t>(d[3]));
            if (resCode != 0u) {
                onNatPmpTimeout();
                return;
            }
            natPmpExternalIp_ = QStringLiteral("%1.%2.%3.%4")
                                    .arg(static_cast<std::uint8_t>(d[8]))
                                    .arg(static_cast<std::uint8_t>(d[9]))
                                    .arg(static_cast<std::uint8_t>(d[10]))
                                    .arg(static_cast<std::uint8_t>(d[11]));
            natPmpStage_ = 2;
            sendNatPmpMapRequest(1u, leaseSeconds_); // UDP
            return;
        }
        if (natPmpStage_ == 2 && d.size() >= 16 &&
            static_cast<std::uint8_t>(d[0]) == 0u &&
            static_cast<std::uint8_t>(d[1]) == 129u) {
            const std::uint16_t resCode =
                (static_cast<std::uint16_t>(static_cast<std::uint8_t>(d[2])) << 8u) |
                static_cast<std::uint16_t>(static_cast<std::uint8_t>(d[3]));
            if (resCode != 0u) {
                onNatPmpTimeout();
                return;
            }
            natPmpStage_ = 3;
            sendNatPmpMapRequest(2u, leaseSeconds_); // TCP
            return;
        }
        if (natPmpStage_ == 3 && d.size() >= 16 &&
            static_cast<std::uint8_t>(d[0]) == 0u &&
            static_cast<std::uint8_t>(d[1]) == 130u) {
            const std::uint16_t resCode =
                (static_cast<std::uint16_t>(static_cast<std::uint8_t>(d[2])) << 8u) |
                static_cast<std::uint16_t>(static_cast<std::uint8_t>(d[3]));
            if (resCode != 0u) {
                onNatPmpTimeout();
                return;
            }
            natPmpTimer_.stop();
            natPmpMappedPort_ =
                (static_cast<std::uint16_t>(static_cast<std::uint8_t>(d[10])) << 8u) |
                static_cast<std::uint16_t>(static_cast<std::uint8_t>(d[11]));
            retireSocket(natPmpSocket_, this);
            natPmpStage_ = 0;

            result_.mapped = true;
            result_.protocol = NatMapProtocol::NatPmp;
            result_.externalIp = natPmpExternalIp_;
            result_.externalPort = natPmpMappedPort_;
            result_.internalPort = targetPort_;
            result_.detail = QStringLiteral("NAT-PMP mapped %1:%2 (TCP+UDP)")
                                 .arg(natPmpExternalIp_)
                                 .arg(natPmpMappedPort_);
            renewTimer_.start(
                static_cast<int>(std::max<std::uint32_t>(60u, leaseSeconds_ / 2u) * 1000u));
            Q_EMIT mappingSucceeded(result_);
            return;
        }
    }
}

void QtNatPortMapper::onNatPmpTimeout() {
    natPmpTimer_.stop();
    if (natPmpSocket_) {
        retireSocket(natPmpSocket_, this);
    }
    natPmpStage_ = 0;
    Q_EMIT mappingFailed(QStringLiteral("No UPnP IGD or NAT-PMP router replied"));
}

void QtNatPortMapper::onLeaseRenewTick() {
    if (!result_.mapped || targetPort_ == 0u) {
        renewTimer_.stop();
        return;
    }
    if (result_.protocol == NatMapProtocol::UpnpIgd && !igdHost_.isEmpty() &&
        !igdControlPath_.isEmpty()) {
        const QString addBody =
            QStringLiteral(
                "<NewRemoteHost></NewRemoteHost>"
                "<NewExternalPort>%1</NewExternalPort>"
                "<NewProtocol>TCP</NewProtocol>"
                "<NewInternalPort>%1</NewInternalPort>"
                "<NewInternalClient>%2</NewInternalClient>"
                "<NewEnabled>1</NewEnabled>"
                "<NewPortMappingDescription>%3</NewPortMappingDescription>"
                "<NewLeaseDuration>%4</NewLeaseDuration>")
                .arg(targetPort_)
                .arg(localIp_, description_)
                .arg(leaseSeconds_);
        startUpnpHttpRequest(
            UpnpStage::AddTcp, igdHost_, igdPort_,
            buildUpnpSoapRequest(igdHost_, igdPort_, igdControlPath_, igdServiceType_,
                                 QStringLiteral("AddPortMapping"), addBody));
    } else if (result_.protocol == NatMapProtocol::NatPmp) {
        startNatPmpDiscovery();
    }
}

} // namespace mnm::net
