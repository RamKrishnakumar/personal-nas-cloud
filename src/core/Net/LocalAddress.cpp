#include "core/Net/LocalAddress.h"

#include <QHostAddress>
#include <QNetworkInterface>
#include <QStringList>
#include <QUdpSocket>

#include <algorithm>

namespace core {
namespace {

/**
 * @brief Where to ask the kernel for a route to.
 *
 * A public address that is not contacted. Nothing is sent, nothing is resolved, and
 * the host does not have to be up — connect() on a UDP socket only consults the
 * routing table. Google's resolver is used because the address is stable and
 * memorable, not because it is involved.
 */
constexpr const char* RouteProbeHost = "8.8.8.8";
constexpr quint16     RouteProbePort = 53;

/// Substrings that mark an interface as virtual. See looksLikeVirtualInterface().
const QStringList& virtualMarkers()
{
    static const QStringList markers{
        QStringLiteral("vethernet"),  QStringLiteral("wsl"),
        QStringLiteral("hyper-v"),    QStringLiteral("virtualbox"),
        QStringLiteral("vmware"),     QStringLiteral("vmnet"),
        QStringLiteral("docker"),     QStringLiteral("tailscale"),
        QStringLiteral("zerotier"),   QStringLiteral("wireguard"),
        QStringLiteral("loopback"),
    };
    return markers;
}

} // namespace

bool isUsableLanAddress(const QHostAddress& address)
{
    if (address.protocol() != QAbstractSocket::IPv4Protocol)
        return false;

    if (address.isLoopback() || address.isLinkLocal())
        return false;

    // The overlay range, RFC 6598. Reachable and real, and still not this function's
    // answer — see the header.
    if (address.isInSubnet(QHostAddress(QStringLiteral("100.64.0.0")), 10))
        return false;

    return true;
}

bool looksLikeVirtualInterface(const QString& humanReadableName)
{
    const QString name = humanReadableName.toLower();

    return std::any_of(virtualMarkers().cbegin(), virtualMarkers().cend(),
                       [&name](const QString& marker) {
                           return name.contains(marker);
                       });
}

QString preferredLanAddress()
{
    // ── The kernel's answer, which is the right one ───────────────────────────
    {
        QUdpSocket probe;
        probe.connectToHost(QHostAddress(QLatin1String(RouteProbeHost)),
                            RouteProbePort);

        // UDP has no handshake, so this normally resolves immediately. The wait is
        // for the local bind, not for the network.
        if (probe.state() == QAbstractSocket::ConnectedState
            || probe.waitForConnected(100)) {

            const QHostAddress local = probe.localAddress();
            if (isUsableLanAddress(local))
                return local.toString();
        }
    }

    // ── No route to the internet: fall back to the interface list ────────────
    // A real configuration for a NAS, so this is not dead code. Virtual adapters are
    // demoted rather than excluded: on a machine that genuinely has nothing else,
    // one of their addresses is still better than claiming there is none.
    QString demoted;

    for (const QNetworkInterface& interface : QNetworkInterface::allInterfaces()) {
        const auto flags = interface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp)
            || !flags.testFlag(QNetworkInterface::IsRunning)
            || flags.testFlag(QNetworkInterface::IsLoopBack)) {
            continue;
        }

        const bool virtualLooking =
            looksLikeVirtualInterface(interface.humanReadableName());

        for (const QNetworkAddressEntry& entry : interface.addressEntries()) {
            const QHostAddress address = entry.ip();
            if (!isUsableLanAddress(address))
                continue;

            if (!virtualLooking)
                return address.toString();

            if (demoted.isEmpty())
                demoted = address.toString();
        }
    }

    return demoted;
}

} // namespace core
