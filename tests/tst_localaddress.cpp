#include "core/Net/LocalAddress.h"

#include <QHostAddress>
#include <QNetworkInterface>
#include <QtTest>

/**
 * @file
 * @brief Coverage for which of this machine's addresses gets advertised.
 *
 * These tests exist because of a defect that survived two releases and could not
 * have been caught by any of the others: the logic lived inside
 * FileServer::localIP(), compiled only into the application executable, which no
 * suite links.
 *
 * What it got wrong is subtle enough to be worth stating. The old test was "is this
 * an RFC 1918 private address", which sounds exactly right and is the property every
 * virtual switch *also* has. WSL, Hyper-V, Docker and VirtualBox each create an
 * adapter in private space — 172.30.128.1 on the machine this was found on, which
 * 172.16.0.0/12 happily accepts — and QNetworkInterface::allInterfaces() returned it
 * ahead of the real Wi-Fi adapter.
 *
 * So the window advertised an address that exists only inside the machine serving
 * it. On the same network it timed out, which is indistinguishable from the server
 * being down, and the address is the last thing anybody thinks to doubt.
 */
class TestLocalAddress : public QObject
{
    Q_OBJECT

private slots:
    void rejectsLoopbackAndLinkLocal();
    void rejectsTheOverlayRange();
    void rejectsIpv6();
    void acceptsOrdinaryLanAddresses();
    void doesNotRejectAVirtualAddressByItsRange();

    void recognisesVirtualInterfaceNames();
    void doesNotFlagRealInterfaceNames();

    void returnsSomethingUsableOrNothing();
    void agreesWithAnInterfaceThisMachineActuallyHas();

    void trustsTheGatewayAndRefusesABystander();
    void trustsAnyoneWhenTheGatewayIsUnknown();
    void readsTheLinuxRoutingTableInTheRightByteOrder();
    void prefersTheLowestMetricDefaultRoute();
    void findsNoGatewayInATableWithoutADefaultRoute();
    void theGatewayIsOnThisMachinesOwnNetwork();
};

void TestLocalAddress::rejectsLoopbackAndLinkLocal()
{
    QVERIFY(!core::isUsableLanAddress(QHostAddress::LocalHost));
    QVERIFY(!core::isUsableLanAddress(QHostAddress(QStringLiteral("127.0.0.1"))));

    // APIPA: what Windows assigns when DHCP fails. Reachable by nothing.
    QVERIFY(!core::isUsableLanAddress(QHostAddress(QStringLiteral("169.254.209.119"))));
}

void TestLocalAddress::rejectsTheOverlayRange()
{
    // A real, reachable address, and still not this function's answer: it belongs to
    // FileServer::overlayIP(). Returning it here would have the window offer a
    // tailnet address as the local-network one — which works from a phone on mobile
    // data and not from the laptop in the next room, the opposite of what the label
    // promises.
    QVERIFY(!core::isUsableLanAddress(QHostAddress(QStringLiteral("100.120.103.3"))));
    QVERIFY(!core::isUsableLanAddress(QHostAddress(QStringLiteral("100.64.0.1"))));
    QVERIFY(!core::isUsableLanAddress(QHostAddress(QStringLiteral("100.127.255.254"))));

    // Just outside the range, and ordinary.
    QVERIFY(core::isUsableLanAddress(QHostAddress(QStringLiteral("100.63.255.255"))));
}

void TestLocalAddress::rejectsIpv6()
{
    // Every URL this feeds would need bracketing, and some clients on a home network
    // still cannot route it.
    QVERIFY(!core::isUsableLanAddress(QHostAddress(QStringLiteral("fd7a:115c:a1e0::1"))));
    QVERIFY(!core::isUsableLanAddress(QHostAddress::LocalHostIPv6));
}

void TestLocalAddress::acceptsOrdinaryLanAddresses()
{
    for (const auto& address : { QStringLiteral("192.168.1.100"),
                                 QStringLiteral("192.168.0.2"),
                                 QStringLiteral("10.0.0.5"),
                                 QStringLiteral("172.16.4.9") }) {
        QVERIFY2(core::isUsableLanAddress(QHostAddress(address)),
                 qPrintable(address));
    }
}

void TestLocalAddress::doesNotRejectAVirtualAddressByItsRange()
{
    // Deliberate, and the point of the whole redesign. 172.30.128.1 is the WSL
    // switch on the machine this bug was found on, and it is indistinguishable from
    // a legitimate 172.16/12 LAN address — plenty of real networks use that range.
    //
    // So this function does not try. Telling them apart is the routing table's job,
    // which is what preferredLanAddress() asks; a range test that excluded 172.16/12
    // would have swapped one wrong answer for another.
    QVERIFY(core::isUsableLanAddress(QHostAddress(QStringLiteral("172.30.128.1"))));
}

void TestLocalAddress::recognisesVirtualInterfaceNames()
{
    for (const auto& name : { QStringLiteral("vEthernet (WSL (Hyper-V firewall))"),
                              QStringLiteral("vEthernet (Default Switch)"),
                              QStringLiteral("VirtualBox Host-Only Network"),
                              QStringLiteral("VMware Network Adapter VMnet8"),
                              QStringLiteral("Tailscale"),
                              QStringLiteral("docker0"),
                              QStringLiteral("ZeroTier One [abc]") }) {
        QVERIFY2(core::looksLikeVirtualInterface(name), qPrintable(name));
    }
}

void TestLocalAddress::doesNotFlagRealInterfaceNames()
{
    // The other half, and the half that would silently break LAN access if it got
    // over-eager: a real adapter wrongly demoted means the fallback skips the only
    // address that works.
    for (const auto& name : { QStringLiteral("WiFi"),
                              QStringLiteral("Wi-Fi"),
                              QStringLiteral("Ethernet"),
                              QStringLiteral("Ethernet 2"),
                              QStringLiteral("eth0"),
                              QStringLiteral("en0"),
                              QStringLiteral("wlan0"),
                              QStringLiteral("Local Area Connection") }) {
        QVERIFY2(!core::looksLikeVirtualInterface(name), qPrintable(name));
    }
}

void TestLocalAddress::returnsSomethingUsableOrNothing()
{
    // The invariant that holds on every machine, including a CI runner with no
    // network at all: whatever comes back is either empty or passes the same test
    // the caller would apply. Anything else means the two halves disagree.
    const QString address = core::preferredLanAddress();

    if (address.isEmpty())
        QSKIP("no usable LAN address on this machine");

    QVERIFY2(core::isUsableLanAddress(QHostAddress(address)),
             qPrintable(QStringLiteral("returned an unusable address: %1")
                            .arg(address)));
}

void TestLocalAddress::agreesWithAnInterfaceThisMachineActuallyHas()
{
    // Not an invention. Whatever the routing table reported has to be an address
    // this machine really holds — which is what catches a mistake in reading the
    // probe socket, and would have caught the original defect only if the machine
    // had no virtual adapters. Kept because it is cheap and it anchors the result in
    // something observable.
    const QString address = core::preferredLanAddress();

    if (address.isEmpty())
        QSKIP("no usable LAN address on this machine");

    bool found = false;
    for (const QNetworkInterface& interface : QNetworkInterface::allInterfaces()) {
        for (const QNetworkAddressEntry& entry : interface.addressEntries()) {
            if (entry.ip().toString() == address)
                found = true;
        }
    }

    QVERIFY2(found, qPrintable(QStringLiteral("%1 is not on any interface")
                                   .arg(address)));
}

// ── The default gateway ─────────────────────────────────────────────────────
//
// Added because UPnP discovery believed the wrong router. Discovery is a multicast
// question and any device may answer it; on a network with a second router behind
// the first, the inner one answers whenever the outer has UPnP switched off, which
// is a common default. Its WAN address then classified the whole connection, and a
// working public link was reported as impossible while the DDNS updater was switched
// off — on a connection where publishing was correct.
//
// The two cases are identical on the wire. The same device gives the same answer
// whether it is upstream of this machine or merely beside it, so the address it
// answered *from* is the only thing that separates them.

void TestLocalAddress::trustsTheGatewayAndRefusesABystander()
{
    // The real numbers. 192.168.1.1 is the gateway; 192.168.1.2 is the second
    // router's WAN side, sitting on the same network and answering for a device that
    // is not in this machine's path at all.
    QVERIFY(core::isGatewayAnswerTrustworthy(QStringLiteral("192.168.1.1"),
                                             QStringLiteral("192.168.1.1")));

    QVERIFY(!core::isGatewayAnswerTrustworthy(QStringLiteral("192.168.1.2"),
                                              QStringLiteral("192.168.1.1")));

    // An IPv4-mapped form of the same address. Compared as addresses rather than as
    // strings, so this matches — string equality would reject the gateway's own
    // answer on a dual-stack socket.
    QVERIFY(core::isGatewayAnswerTrustworthy(QStringLiteral("::ffff:192.168.1.1"),
                                             QStringLiteral("192.168.1.1")));
}

void TestLocalAddress::trustsAnyoneWhenTheGatewayIsUnknown()
{
    // Deliberate, and the safer of the two mistakes on offer. There is no portable
    // way to read the routing table — macOS has no implementation here — and a
    // filter that rejected every answer because it could not determine the gateway
    // would replace a wrong diagnosis with none at all.
    QVERIFY(core::isGatewayAnswerTrustworthy(QStringLiteral("192.168.1.2"),
                                             QString()));
    QVERIFY(core::isGatewayAnswerTrustworthy(QStringLiteral("10.0.0.7"),
                                             QStringLiteral("   ")));

    // A responder with no address is still refused when a gateway is known: that is
    // a malformed datagram rather than an unknown gateway.
    QVERIFY(!core::isGatewayAnswerTrustworthy(QString(),
                                              QStringLiteral("192.168.1.1")));
}

void TestLocalAddress::readsTheLinuxRoutingTableInTheRightByteOrder()
{
    // The byte order is the whole reason this is a tested function rather than four
    // inline lines. /proc/net/route stores addresses little-endian, so 0101A8C0 is
    // 192.168.1.1 — and reading it the other way round yields 192.168.1.1 reversed
    // to 1.1.168.192, which is a perfectly plausible-looking address that is simply
    // wrong, and would silently reject every UPnP answer on the network.
    const QByteArray table =
        "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\n"
        "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\n"
        "wlan0\t0001A8C0\t00000000\t0001\t0\t0\t600\t00FFFFFF\n";

    QCOMPARE(core::gatewayFromProcNetRoute(table),
             QStringLiteral("192.168.1.1"));
}

void TestLocalAddress::prefersTheLowestMetricDefaultRoute()
{
    // A laptop with Wi-Fi and Ethernet both up has two default routes, and only one
    // of them is in use. Taking the first row would pick whichever the kernel
    // happened to list first.
    const QByteArray table =
        "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\n"
        "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\n"
        "eth0\t00000000\t0100A8C0\t0003\t0\t0\t100\t00000000\n";

    // eth0, metric 100, gateway 192.168.0.1.
    QCOMPARE(core::gatewayFromProcNetRoute(table),
             QStringLiteral("192.168.0.1"));
}

void TestLocalAddress::findsNoGatewayInATableWithoutADefaultRoute()
{
    // A machine with a LAN and no uplink, which is a real NAS configuration. Empty
    // is the honest answer, and it reads as "do not filter".
    const QByteArray table =
        "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\n"
        "wlan0\t0001A8C0\t00000000\t0001\t0\t0\t600\t00FFFFFF\n";

    QVERIFY(core::gatewayFromProcNetRoute(table).isEmpty());

    // Header only, and nothing at all.
    QVERIFY(core::gatewayFromProcNetRoute(
                QByteArrayLiteral("Iface\tDestination\tGateway\n")).isEmpty());
    QVERIFY(core::gatewayFromProcNetRoute(QByteArray()).isEmpty());
}

void TestLocalAddress::theGatewayIsOnThisMachinesOwnNetwork()
{
    // Run against the real routing table, and necessarily loose about what it finds:
    // this has to pass on a CI runner with no gateway at all, and on macOS where
    // there is deliberately no implementation.
    //
    // What it does pin down is the relationship that makes the filter work. A
    // gateway on a different network from every address this machine holds could
    // never be the source of a UPnP answer, so it would reject everything — the one
    // failure mode of this change that would be invisible, because its symptom is
    // the absence of a diagnosis rather than a wrong one.
    const QString gateway = core::defaultGatewayAddress();

    if (gateway.isEmpty())
        QSKIP("no default gateway on this machine, or no implementation here");

    const QHostAddress router(gateway);
    QVERIFY2(!router.isNull(), qPrintable(gateway));
    QCOMPARE(router.protocol(), QAbstractSocket::IPv4Protocol);

    bool sharesANetwork = false;

    for (const QNetworkInterface& adapter : QNetworkInterface::allInterfaces()) {
        for (const QNetworkAddressEntry& entry : adapter.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol)
                continue;

            if (entry.prefixLength() <= 0)
                continue;

            if (router.isInSubnet(entry.ip(), entry.prefixLength()))
                sharesANetwork = true;
        }
    }

    QVERIFY2(sharesANetwork,
             qPrintable(QStringLiteral("%1 is on none of this machine's networks")
                            .arg(gateway)));
}

QTEST_MAIN(TestLocalAddress)
#include "tst_localaddress.moc"
