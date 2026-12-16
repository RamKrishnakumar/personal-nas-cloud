#include "core/Net/PublicAddress.h"

#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

/**
 * @file
 * @brief Coverage for reading the public address, and for the link built from it.
 *
 * Two pure functions and one watcher. The functions carry the parts that bite:
 *
 *   - `parsePublicAddress` exists because a 200 is not an address. A captive portal
 *     answers with a login page, a proxy answers with its own address, and an
 *     NXDOMAIN-hijacking resolver — which this project has actually met, serving
 *     advertisements for a mistyped hostname — answers with HTML. Published
 *     unchecked, any of them becomes a link offered to the owner as their own.
 *   - `directAddressUrl` exists for the IPv6 bracket. `http://2001:db8::1:9090` has
 *     no way to say where the address ends and the port begins, and this connection
 *     has a routable IPv6 address, so it is reachable code rather than a formality.
 *
 * The watcher is driven against a local socket rather than ipify, so the suite needs
 * no internet and cannot be made to fail by somebody else's outage.
 */
class TestPublicAddress : public QObject
{
    Q_OBJECT

private slots:
    // ── Parsing a reply ───────────────────────────────────────────────────
    void readsAPlainAddress();
    void toleratesSurroundingWhitespace();
    void readsAnIpv6Address();
    void rejectsAnHtmlPage();
    void rejectsSomethingThatIsNotAnAddress();
    void rejectsAnAddressThatCannotBePublic();

    // ── Building the link ─────────────────────────────────────────────────
    void buildsAPlainHttpUrl();
    void bracketsAnIpv6Address();
    void buildsNothingWithoutAnAddress();

    // ── The watcher ───────────────────────────────────────────────────────
    void reportsTheFirstAddressWithNoPrevious();
    void reportsAChangeWithBothAddresses();
    void staysQuietWhenTheAddressIsUnchanged();
    void reportsAFailureWithoutForgettingTheAddress();
};

namespace {

/// Answers every request with one canned body. Stands in for ipify.
class FakeAddressService
{
public:
    bool listen() { return m_server.listen(QHostAddress::LocalHost, 0); }

    QString url() const
    {
        return QStringLiteral("http://127.0.0.1:%1/").arg(m_server.serverPort());
    }

    void setBody(const QByteArray& body) { m_body = body; }

    FakeAddressService()
    {
        QObject::connect(&m_server, &QTcpServer::newConnection, &m_server, [this] {
            auto* client = m_server.nextPendingConnection();

            QObject::connect(client, &QTcpSocket::readyRead, client, [this, client] {
                // Enough of a request to know one arrived; the contents do not matter.
                client->readAll();

                client->write("HTTP/1.1 200 OK\r\n");
                client->write("Content-Type: text/plain\r\n");
                client->write(QStringLiteral("Content-Length: %1\r\n\r\n")
                                  .arg(m_body.size())
                                  .toUtf8());
                client->write(m_body);
                client->flush();
                client->disconnectFromHost();
            });
        });
    }

private:
    QTcpServer m_server;
    QByteArray m_body = QByteArrayLiteral("117.192.33.76");
};

} // namespace

// ── Parsing a reply ─────────────────────────────────────────────────────────

void TestPublicAddress::readsAPlainAddress()
{
    QCOMPARE(core::parsePublicAddress(QByteArrayLiteral("117.192.33.76")),
             QStringLiteral("117.192.33.76"));
}

void TestPublicAddress::toleratesSurroundingWhitespace()
{
    // A trailing newline is ordinary and must not read as a different address, which
    // would otherwise send an email every five minutes for ever.
    QCOMPARE(core::parsePublicAddress(QByteArrayLiteral("117.192.33.76\n")),
             QStringLiteral("117.192.33.76"));
    QCOMPARE(core::parsePublicAddress(QByteArrayLiteral("  117.192.33.76\r\n")),
             QStringLiteral("117.192.33.76"));
}

void TestPublicAddress::readsAnIpv6Address()
{
    // Accepted rather than rejected, because a service reached over IPv6 answers with
    // an IPv6 address — and this connection has one.
    QCOMPARE(core::parsePublicAddress(
                 QByteArrayLiteral("2001:4490:4c09:8bb1:2456:e155:3f7e:56a4")),
             QStringLiteral("2001:4490:4c09:8bb1:2456:e155:3f7e:56a4"));
}

void TestPublicAddress::rejectsAnHtmlPage()
{
    // The realistic failure, and the one that was actually encountered: a resolver
    // that monetises unknown names answered a lookup with an advertisement, over a
    // perfectly valid 200.
    QVERIFY(core::parsePublicAddress(
                QByteArrayLiteral("<a href=\"http://meadh-nxo.info/\">Moved</a>"))
                .isEmpty());

    QVERIFY(core::parsePublicAddress(
                QByteArrayLiteral("<html><body>Sign in to continue</body></html>"))
                .isEmpty());
}

void TestPublicAddress::rejectsSomethingThatIsNotAnAddress()
{
    for (const QByteArray& body : { QByteArrayLiteral(""),
                                    QByteArrayLiteral("   "),
                                    QByteArrayLiteral("not an address"),
                                    QByteArrayLiteral("999.1.1.1"),
                                    // QHostAddress accepts inet_aton's legacy short
                                    // forms, so without an explicit round-trip check
                                    // these parse as 1.2.0.3 and 1.2.3.4 — an address
                                    // nobody is at, published as the owner's own.
                                    QByteArrayLiteral("1.2.3"),
                                    QByteArrayLiteral("16909060"),
                                    QByteArrayLiteral("117.192.33.76 117.192.33.77") }) {
        QVERIFY2(core::parsePublicAddress(body).isEmpty(), body.constData());
    }
}

void TestPublicAddress::rejectsAnAddressThatCannotBePublic()
{
    // A loopback or link-local answer means the request never left the machine — a
    // proxy, or the service's name pointing somewhere local. Publishing it would offer
    // the owner a link to their own loopback as their public address.
    QVERIFY(core::parsePublicAddress(QByteArrayLiteral("127.0.0.1")).isEmpty());
    QVERIFY(core::parsePublicAddress(QByteArrayLiteral("::1")).isEmpty());
    QVERIFY(core::parsePublicAddress(QByteArrayLiteral("169.254.1.1")).isEmpty());
}

// ── Building the link ───────────────────────────────────────────────────────

void TestPublicAddress::buildsAPlainHttpUrl()
{
    // Plain HTTP on purpose and permanently: no public certificate authority issues
    // for a bare address, so https here could only ever be a browser warning — which
    // is worse than http, because it teaches whoever receives the link to click
    // through the warning that distinguishes a real interception from an expected one.
    QCOMPARE(core::directAddressUrl(QStringLiteral("117.192.33.76"), 9090),
             QStringLiteral("http://117.192.33.76:9090"));
}

void TestPublicAddress::bracketsAnIpv6Address()
{
    // RFC 3986 §3.2.2. Without the brackets the port is unparseable and the link is
    // silently broken for anybody whose service answers over IPv6.
    QCOMPARE(core::directAddressUrl(QStringLiteral("2001:db8::1"), 9090),
             QStringLiteral("http://[2001:db8::1]:9090"));
}

void TestPublicAddress::buildsNothingWithoutAnAddress()
{
    // Empty rather than "http://:9090", so a caller can use the result as its own
    // test for whether there is a row to show.
    QVERIFY(core::directAddressUrl(QString(), 9090).isEmpty());
    QVERIFY(core::directAddressUrl(QStringLiteral("   "), 9090).isEmpty());
}

// ── The watcher ─────────────────────────────────────────────────────────────

void TestPublicAddress::reportsTheFirstAddressWithNoPrevious()
{
    FakeAddressService service;
    QVERIFY(service.listen());

    core::PublicAddressWatcher watcher;
    watcher.setServiceUrl(service.url());

    QSignalSpy changed(&watcher, &core::PublicAddressWatcher::addressChanged);

    watcher.checkNow();
    QVERIFY(changed.wait(10'000));

    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.first().at(0).toString(), QStringLiteral("117.192.33.76"));

    // Empty previous, which is how a caller tells "this is your address" from "your
    // address moved". The two want different wording in an email and the distinction
    // cannot be recovered afterwards.
    QVERIFY(changed.first().at(1).toString().isEmpty());

    QCOMPARE(watcher.address(), QStringLiteral("117.192.33.76"));
}

void TestPublicAddress::reportsAChangeWithBothAddresses()
{
    FakeAddressService service;
    QVERIFY(service.listen());

    core::PublicAddressWatcher watcher;
    watcher.setServiceUrl(service.url());

    QSignalSpy changed(&watcher, &core::PublicAddressWatcher::addressChanged);

    watcher.checkNow();
    QVERIFY(changed.wait(10'000));

    // The event the whole feature exists for: the provider hands out a new address.
    service.setBody(QByteArrayLiteral("117.247.30.50"));
    watcher.checkNow();
    QVERIFY(changed.wait(10'000));

    QCOMPARE(changed.count(), 2);
    QCOMPARE(changed.at(1).at(0).toString(), QStringLiteral("117.247.30.50"));
    QCOMPARE(changed.at(1).at(1).toString(), QStringLiteral("117.192.33.76"));
}

void TestPublicAddress::staysQuietWhenTheAddressIsUnchanged()
{
    // The guard that makes this usable rather than infuriating: without it every poll
    // is an email, the owner stops reading them, and the one that matters is missed.
    FakeAddressService service;
    QVERIFY(service.listen());

    core::PublicAddressWatcher watcher;
    watcher.setServiceUrl(service.url());

    QSignalSpy changed(&watcher, &core::PublicAddressWatcher::addressChanged);
    QSignalSpy confirmed(&watcher, &core::PublicAddressWatcher::addressConfirmed);

    watcher.checkNow();
    QVERIFY(changed.wait(10'000));

    watcher.checkNow();
    QVERIFY(confirmed.wait(10'000));

    // Confirmed twice, changed once. Both signals exist precisely so the log can say
    // the check ran without the UI treating it as news.
    QCOMPARE(confirmed.count(), 2);
    QCOMPARE(changed.count(), 1);
}

void TestPublicAddress::reportsAFailureWithoutForgettingTheAddress()
{
    FakeAddressService service;
    QVERIFY(service.listen());

    core::PublicAddressWatcher watcher;
    watcher.setServiceUrl(service.url());

    QSignalSpy changed(&watcher, &core::PublicAddressWatcher::addressChanged);
    watcher.checkNow();
    QVERIFY(changed.wait(10'000));

    // Now the service starts answering with rubbish, which is what a captive portal
    // or a hijacking resolver looks like.
    service.setBody(QByteArrayLiteral("<html>nope</html>"));

    QSignalSpy failed(&watcher, &core::PublicAddressWatcher::lookupFailed);
    watcher.checkNow();
    QVERIFY(failed.wait(10'000));

    // The address survives. A service that has stopped answering sensibly is not
    // evidence the household has lost its address, and blanking the link on that
    // basis would be wrong far more often than right.
    QCOMPARE(watcher.address(), QStringLiteral("117.192.33.76"));
    QCOMPARE(changed.count(), 1);
}

QTEST_MAIN(TestPublicAddress)
#include "tst_publicaddress.moc"
