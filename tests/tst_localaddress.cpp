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

QTEST_MAIN(TestLocalAddress)
#include "tst_localaddress.moc"
