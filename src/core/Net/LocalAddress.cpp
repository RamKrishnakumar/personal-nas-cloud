#include "core/Net/LocalAddress.h"

#include <QFile>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QStringList>
#include <QUdpSocket>
#include <QtEndian>

#include <algorithm>
#include <limits>

#if defined(Q_OS_WIN)
// Before iphlpapi.h, which depends on it. Including them the other way round fails
// with a wall of redeclaration errors that names neither header.
#  include <winsock2.h>
#  include <iphlpapi.h>

// Windows defines `interface` as a macro for `struct`, by way of the COM headers
// that iphlpapi drags in. This file uses `interface` as a loop variable over
// QNetworkInterface, which then stops compiling with a dozen errors that point at
// the loop and never mention a macro. Undefined rather than renaming the variable:
// the macro is the unreasonable party, and the name reads correctly everywhere else
// in the project.
#  undef interface
#endif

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

// ── The default gateway ─────────────────────────────────────────────────────

bool isGatewayAnswerTrustworthy(const QString& responder, const QString& gateway)
{
    // Unknown gateway means no filtering. Deliberate, and the safer of the two
    // mistakes available: a filter that rejects everything because it could not
    // determine the gateway replaces a wrong diagnosis with none at all, and the
    // wrong diagnosis is at least visible.
    if (gateway.trimmed().isEmpty())
        return true;

    if (responder.trimmed().isEmpty())
        return false;

    // Compared as addresses rather than strings, so that a responder reported as
    // "::ffff:192.168.1.1" matches a gateway of "192.168.1.1". Qt normalises
    // IPv4-mapped forms on construction, which string equality would not.
    const QHostAddress from(responder.trimmed());
    const QHostAddress router(gateway.trimmed());

    if (from.isNull() || router.isNull())
        return responder.trimmed() == gateway.trimmed();

    return from.isEqual(router, QHostAddress::ConvertV4MappedToIPv4);
}

QString gatewayFromProcNetRoute(const QByteArray& table)
{
    // Iface  Destination  Gateway  Flags  RefCnt  Use  Metric  Mask ...
    // wlan0  00000000     0101A8C0 0003   0       0    600     00000000
    //
    // The default route is the one whose destination is all zeroes. Addresses are
    // little-endian hex, so 0101A8C0 reads back as 192.168.1.1.
    QString best;
    int     bestMetric = std::numeric_limits<int>::max();

    const QList<QByteArray> lines = table.split('\n');

    for (qsizetype i = 1; i < lines.size(); ++i) {   // Skip the header row.
        const QList<QByteArray> columns =
            lines.at(i).simplified().split(' ');

        if (columns.size() < 8)
            continue;

        if (columns.at(1) != QByteArrayLiteral("00000000"))
            continue;   // Not the default route.

        bool ok = false;
        const quint32 raw = columns.at(2).toUInt(&ok, 16);
        if (!ok || raw == 0)
            continue;

        // Lowest metric wins, which matters on a machine with both Wi-Fi and
        // Ethernet up: both have a default route and only one is in use.
        const int metric = columns.at(6).toInt();
        if (metric >= bestMetric)
            continue;

        // The kernel prints the network-order address as a host integer, so the hex
        // reads back reversed on a little-endian machine: 0101A8C0 is 192.168.1.1.
        //
        // qFromBigEndian on the *value* is what makes this right on both byte
        // orders, rather than an unconditional swap: on a big-endian host the
        // kernel's printed value already reads in the correct order, and swapping it
        // would break what was already correct. QHostAddress(quint32) wants the
        // first octet in the most significant byte, which is what this produces.
        const QHostAddress parsed(qFromBigEndian<quint32>(raw));

        bestMetric = metric;
        best       = parsed.toString();
    }

    return best;
}

QString defaultGatewayAddress()
{
#if defined(Q_OS_WIN)
    // GetBestRoute for 8.8.8.8 asks Windows the same question preferredLanAddress()
    // asks the kernel, and gets the other half of the answer: not which address we
    // would send from, but which router we would send to. Reading the whole
    // forwarding table and picking a row ourselves would duplicate a decision
    // Windows has already made, including the metric comparison.
    MIB_IPFORWARDROW route = {};

    // Destination and source in network byte order. The source is left zero, which
    // means "whichever interface Windows would choose".
    const DWORD destination = qToBigEndian<quint32>(0x08080808u);   // 8.8.8.8

    if (GetBestRoute(destination, 0, &route) != NO_ERROR)
        return {};

    const quint32 gateway = qFromBigEndian<quint32>(quint32(route.dwForwardNextHop));

    // Zero for an on-link destination, which a default route never is. Treated as
    // "unknown" rather than as 0.0.0.0.
    if (gateway == 0)
        return {};

    return QHostAddress(gateway).toString();

#elif defined(Q_OS_LINUX)
    QFile table(QStringLiteral("/proc/net/route"));

    if (!table.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};

    return gatewayFromProcNetRoute(table.readAll());

#else
    // macOS and the BSDs keep this behind a sysctl route-table dump, which is a
    // meaningful amount of code for a filter that degrades safely without it. Left
    // unimplemented on purpose: isGatewayAnswerTrustworthy() reads empty as "do not
    // filter", so these platforms keep the behaviour they have today, and the
    // classification fix in ConnectionCheck applies to them regardless.
    //
    // Worth revisiting if a second-router misdiagnosis is ever reported on macOS.
    return {};
#endif
}

} // namespace core
