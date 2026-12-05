#include "core/Net/ConnectionCheck.h"

#include "core/Net/LocalAddress.h"
#include "core/Net/Upnp.h"

#include <QDebug>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

namespace core {

const char* const PublicAddressService = "https://api.ipify.org?format=text";

namespace {

/// Milliseconds allowed for the public-address lookup.
constexpr int PublicAddressTimeoutMs = 8'000;

/**
 * @brief True for the range RFC 6598 reserves for carrier-grade NAT.
 *
 * A weak signal on its own — providers do not have to use it, and the one this was
 * developed against does not — but conclusive when it does match: an address in here
 * is never routable on the public internet.
 */
bool isReservedForCarrierNat(const QString& address)
{
    const QHostAddress parsed(address);
    if (parsed.protocol() != QAbstractSocket::IPv4Protocol)
        return false;

    return parsed.isInSubnet(QHostAddress(QStringLiteral("100.64.0.0")), 10);
}

/**
 * @brief True for RFC 1918 private space.
 *
 * Used on the *router's* reported WAN address, where it means something quite
 * specific: a provider's NAT hands its customers either a carrier address or a
 * public one, never 192.168.x. So a router whose WAN side is in private space has
 * another router of the household's own in front of it.
 *
 * This is the same test that was wrong in FileServer::localIP() — see
 * core::isUsableLanAddress() — and it is right here for the opposite reason. There
 * the question was "is this address reachable by a peer", which private space does
 * not answer. Here the question is "is the thing upstream of this router the
 * provider's", and private space answers it conclusively.
 */
bool isPrivateAddress(const QString& address)
{
    const QHostAddress parsed(address);
    if (parsed.protocol() != QAbstractSocket::IPv4Protocol)
        return false;

    return parsed.isInSubnet(QHostAddress(QStringLiteral("10.0.0.0")), 8)
           || parsed.isInSubnet(QHostAddress(QStringLiteral("172.16.0.0")), 12)
           || parsed.isInSubnet(QHostAddress(QStringLiteral("192.168.0.0")), 16);
}

} // namespace

QString describeConnectionType(ConnectionType type)
{
    switch (type) {
    case ConnectionType::PublicIp:
        return QObject::tr("Public IP address");
    case ConnectionType::CarrierNat:
        return QObject::tr("Behind the provider's NAT");
    case ConnectionType::DoubleNat:
        return QObject::tr("Behind a second router");
    case ConnectionType::Unknown:
        break;
    }

    return QObject::tr("Not determined");
}

QString connectionTypeToString(ConnectionType type)
{
    switch (type) {
    case ConnectionType::PublicIp:
        return QStringLiteral("public");
    case ConnectionType::CarrierNat:
        return QStringLiteral("carrierNat");
    case ConnectionType::DoubleNat:
        return QStringLiteral("doubleNat");
    case ConnectionType::Unknown:
        break;
    }

    return QStringLiteral("unknown");
}

ConnectionType connectionTypeFromString(const QString& text)
{
    const QString value = text.trimmed().toLower();

    if (value == QLatin1String("public"))
        return ConnectionType::PublicIp;

    if (value == QLatin1String("carriernat"))
        return ConnectionType::CarrierNat;

    if (value == QLatin1String("doublenat"))
        return ConnectionType::DoubleNat;

    return ConnectionType::Unknown;
}

ConnectionType classifyConnection(const QString& routerWanIp, const QString& publicIp)
{
    // Without a public address there is nothing to compare and nothing to conclude.
    // Saying so beats guessing, because every wrong guess here sends the owner down
    // a setup path that cannot work.
    if (publicIp.trimmed().isEmpty())
        return ConnectionType::Unknown;

    if (routerWanIp.trimmed().isEmpty()) {
        // No answer from the router. The reserved range still settles it when it
        // matches; otherwise this is genuinely unknown, and claiming otherwise is
        // what the range check alone gets wrong on providers using squat space.
        return isReservedForCarrierNat(publicIp) ? ConnectionType::CarrierNat
                                                 : ConnectionType::Unknown;
    }

    // The direct question, and the reliable answer: the router either holds the
    // address the internet sees, or something between them does.
    if (routerWanIp.trimmed() == publicIp.trimmed())
        return ConnectionType::PublicIp;

    // Something is in between — and *whose* it is follows from the address it gave.
    //
    // A provider's NAT hands out a carrier address or a public one, never 192.168.x.
    // So a private WAN address means the device upstream is the household's own
    // second router, which is a different situation with different advice and, more
    // importantly, different DDNS behaviour: the public address is still theirs.
    //
    // Reporting both of these as CarrierNat is what stopped the updater on a working
    // connection. See ConnectionType::DoubleNat.
    if (isPrivateAddress(routerWanIp))
        return ConnectionType::DoubleNat;

    return ConnectionType::CarrierNat;
}

ConnectionCheck::ConnectionCheck(UpnpClient* upnp, QObject* parent)
    : QObject(parent)
    , m_upnp(upnp)
    , m_net(std::make_unique<QNetworkAccessManager>())
{
}

ConnectionCheck::~ConnectionCheck() = default;

void ConnectionCheck::start()
{
    m_routerWanIp.clear();
    m_publicIp.clear();
    m_routerDone = false;
    m_publicDone = false;
    m_concluded  = false;

    fetchPublicAddress();

    if (!m_upnp) {
        m_routerDone = true;
        conclude();
        return;
    }

    // Told which router to believe before discovery starts. Without this the inner
    // router of a two-router network answers on behalf of a device that is not in
    // this machine's path, and its WAN address — private, and nothing to do with the
    // internet edge — classifies the whole connection. Empty on a platform that
    // cannot determine the gateway, which accepts any responder as before.
    const QString gateway = defaultGatewayAddress();
    m_upnp->setExpectedGateway(QHostAddress(gateway));

    // Logged, because without it "why was that answer believed" takes a routing
    // table and a guess to work out — which is exactly what it took the first time.
    // Empty is an ordinary outcome and says so rather than looking like a failure.
    if (gateway.isEmpty()) {
        qInfo() << "[Connection] This machine's gateway could not be determined, so "
                   "any UPnP answer will be accepted.";
    } else {
        qInfo().noquote() << "[Connection] Routing through" << gateway
                          << "— only UPnP answers from there are believed.";
    }

    // Both run at once. They are independent, and running them in sequence would
    // make the window wait for the sum of two timeouts instead of the larger.
    connect(m_upnp, &UpnpClient::externalAddressReceived, this,
            [this](const QString& address) {
        m_routerWanIp = address;
        m_routerDone  = true;
        conclude();
    });

    connect(m_upnp, &UpnpClient::failed, this, [this](const QString& reason) {
        qDebug() << "[Connection] Router would not report its address:" << reason;
        m_routerDone = true;
        conclude();
    });

    connect(m_upnp, &UpnpClient::discoveryFinished, this, [this](bool found) {
        if (found) {
            m_upnp->requestExternalAddress();
            return;
        }

        m_routerDone = true;
        conclude();
    });

    m_upnp->discover();
}

void ConnectionCheck::fetchPublicAddress()
{
    QNetworkRequest request(QUrl(QString::fromLatin1(PublicAddressService)));
    request.setTransferTimeout(PublicAddressTimeoutMs);

    QNetworkReply* reply = m_net->get(request);

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();

        if (reply->error() == QNetworkReply::NoError) {
            const QString body = QString::fromUtf8(reply->readAll()).trimmed();

            // Validated rather than trusted. A captive portal or a provider error
            // page answers 200 with HTML, and treating that as an address would make
            // the comparison below nonsense.
            if (!QHostAddress(body).isNull())
                m_publicIp = body;
            else
                qDebug() << "[Connection] Public address service returned no address.";
        } else {
            qDebug() << "[Connection] Public address lookup failed:"
                     << reply->errorString();
        }

        m_publicDone = true;
        conclude();
    });
}

void ConnectionCheck::conclude()
{
    if (!m_routerDone || !m_publicDone)
        return;

    // Emitted at most once per start(), and the guard is not defensive padding.
    // Three separate UpnpClient signals land in this function — externalAddressReceived,
    // failed and discoveryFinished — and a router that answers discovery and then
    // fails the address request reaches it twice. Each emission runs the whole of
    // MainWindow::applyRemoteMethod(), which recreates the certificate renewer,
    // restarts the DDNS updater and may request a certificate: work that is wasteful
    // the second time and, because it destroys and rebuilds objects, exactly the kind
    // that must not happen while an earlier emission of this signal is still on the
    // stack.
    if (m_concluded)
        return;

    m_concluded = true;
    m_result    = classifyConnection(m_routerWanIp, m_publicIp);

    qInfo().noquote() << "[Connection]" << explanation();

    emit finished(m_result);
}

QString ConnectionCheck::explanation() const
{
    if (m_publicIp.isEmpty())
        return tr("Could not reach the internet to check the public address.");

    if (m_routerWanIp.isEmpty()) {
        if (m_result == ConnectionType::CarrierNat) {
            return tr("The internet sees %1, which is a range reserved for "
                      "provider-level NAT. Forwarding a port cannot work.")
                .arg(m_publicIp);
        }

        return tr("The internet sees %1. The router would not report its own "
                  "address, so this is unconfirmed — compare that number against "
                  "the WAN address on the router's admin page. If they differ, "
                  "forwarding a port cannot work.")
            .arg(m_publicIp);
    }

    if (m_result == ConnectionType::PublicIp) {
        return tr("The router holds %1, which is also what the internet sees. "
                  "Forwarding a port will work.")
            .arg(m_publicIp);
    }

    if (m_result == ConnectionType::DoubleNat) {
        // Says what to do, because unlike the provider's NAT this one can be fixed.
        // Both remedies are given: forwarding on both routers keeps the two networks
        // separate, and access-point mode removes the problem rather than solving it
        // twice, which is the better answer for most households.
        return tr("This router holds %1, a private address, so another router of "
                  "yours sits in front of it — the internet sees %2. A public link "
                  "needs a forwarding rule on both routers. Putting the inner router "
                  "into access-point mode instead leaves one network and one rule. "
                  "%2 is still your own address, so the hostname is kept up to date "
                  "either way.")
            .arg(m_routerWanIp, m_publicIp);
    }

    return tr("The router holds %1 but the internet sees %2. The provider operates "
              "a NAT in between, so forwarding a port cannot work — nothing on the "
              "internet can address the router.")
        .arg(m_routerWanIp, m_publicIp);
}

} // namespace core
