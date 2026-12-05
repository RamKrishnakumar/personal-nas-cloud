#include "core/Net/ExternalReach.h"

#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

/**
 * @file
 * @brief Coverage for interpreting a connection attempt made from the internet.
 *
 * The mapping below is the entire diagnostic value of the feature, and it is worth
 * stating why it earns its own suite.
 *
 * A port forward for the right port, pointing at the right machine, enabled, on a
 * connection with a genuine public address, did nothing for a day. Everything
 * visible from inside the network said it was correct, because it was correct — an
 * older rule claimed the same external port and the router matched that one instead.
 * One attempt from outside settled it in a single request, and what settled it was
 * not "failed" but *how* it failed: refused, not timed out.
 *
 * So the tests here are mostly about that distinction surviving contact with text
 * written by somebody else. The wording belongs to whichever checking service is
 * configured and to whatever HTTP library it happens to be built on, which is why
 * the matching is on error codes rather than sentences.
 */
class TestExternalReach : public QObject
{
    Q_OBJECT

private slots:
    // ── The distinction the feature exists for ────────────────────────────
    void readsARefusalAsNothingBeingForwarded();
    void readsATimeoutAsSomethingDiscardingPackets();
    void refusedAndTimedOutGiveDifferentNextSteps();
    void prefersRefusedWhenBothAreMentioned();

    // ── Success ───────────────────────────────────────────────────────────
    void readsASuccessfulFetchAsReachable();
    void treatsOurOwnSignInPageAsReachable();

    // ── Things that are not the owner's fault ─────────────────────────────
    void separatesTheServiceFailingFromThePortBeingShut();
    void reportsAnUnresolvableNameSeparately();
    void refusesToGuessFromAnUnrecognisedReply();

    // ── Shapes of wording from different runtimes ─────────────────────────
    void recognisesRefusalsFromSeveralRuntimes();
    void recognisesTimeoutsFromSeveralRuntimes();

    // ── The live object ───────────────────────────────────────────────────
    void answersImmediatelyWithNoAddress();
    void runsAgainstAStandInService();
    void everyVerdictHasAName();
};

// ── The distinction ─────────────────────────────────────────────────────────

void TestExternalReach::readsARefusalAsNothingBeingForwarded()
{
    const core::ReachResult result = core::interpretExternalReach(
        200, QString(),
        QStringLiteral("connect ECONNREFUSED 117.247.30.50:9090"),
        QStringLiteral("nestdrive.myddns.me:9090"));

    QCOMPARE(result.verdict, core::ReachVerdict::Refused);

    // The two things a refusal rules out, and the reason it is the most useful
    // answer of the three: a reset had to come from a real device at that address,
    // so the packets arrive and the provider is not filtering them.
    QVERIFY(!result.detail.isEmpty());
    QVERIFY(!result.nextStep.isEmpty());
}

void TestExternalReach::readsATimeoutAsSomethingDiscardingPackets()
{
    const core::ReachResult result = core::interpretExternalReach(
        200, QString(),
        QStringLiteral("connect ETIMEDOUT 117.247.30.50:9090"),
        QStringLiteral("nestdrive.myddns.me:9090"));

    QCOMPARE(result.verdict, core::ReachVerdict::Filtered);
    QVERIFY(!result.nextStep.isEmpty());
}

void TestExternalReach::refusedAndTimedOutGiveDifferentNextSteps()
{
    // The property that matters more than either verdict on its own. These are the
    // same symptom in a browser and opposite causes, so being sent to the same place
    // for both would waste exactly the time this feature is meant to save: one is
    // the router's forwarding table, the other is a firewall or the provider.
    const core::ReachResult refused = core::interpretExternalReach(
        200, QString(), QStringLiteral("ECONNREFUSED"), QStringLiteral("x:9090"));

    const core::ReachResult filtered = core::interpretExternalReach(
        200, QString(), QStringLiteral("ETIMEDOUT"), QStringLiteral("x:9090"));

    QVERIFY(refused.verdict != filtered.verdict);
    QVERIFY(refused.headline != filtered.headline);
    QVERIFY(refused.nextStep != filtered.nextStep);

    // And the refusal names the cause that actually bit: a duplicate rule on the
    // same external port, which routers resolve by matching the first and ignoring
    // the rest, with no warning anywhere.
    QVERIFY2(refused.nextStep.contains(QStringLiteral("same external port")),
             qPrintable(refused.nextStep));
}

void TestExternalReach::prefersRefusedWhenBothAreMentioned()
{
    // A service that retries can report a refusal and then give up, mentioning
    // both. Of the two, refused is the stronger evidence — it took a real reset
    // from a real device to produce it, while a timeout is the absence of anything.
    const core::ReachResult result = core::interpretExternalReach(
        200, QString(),
        QStringLiteral("connect ECONNREFUSED 1.2.3.4:9090; retry timed out"),
        QStringLiteral("x:9090"));

    QCOMPARE(result.verdict, core::ReachVerdict::Refused);
}

// ── Success ─────────────────────────────────────────────────────────────────

void TestExternalReach::readsASuccessfulFetchAsReachable()
{
    const core::ReachResult result = core::interpretExternalReach(
        200, QString(),
        QStringLiteral("<html><title>NestDrive</title></html>"),
        QStringLiteral("nestdrive.myddns.me:9090"));

    QCOMPARE(result.verdict, core::ReachVerdict::Open);

    // Nothing to do, so nothing is suggested. A next step on a working result is
    // noise that teaches the owner to ignore the field.
    QVERIFY(result.nextStep.isEmpty());
}

void TestExternalReach::treatsOurOwnSignInPageAsReachable()
{
    // The case that would be easy to get backwards, and expensive: a 401 from the
    // sign-in gate is the *expected* answer from a correctly protected server, and
    // it proves reachability exactly as well as a 200 does. What is checked is the
    // status the checking *service* returned, never the one our own server did —
    // requiring 200 would report a properly secured NestDrive as unreachable.
    const core::ReachResult result = core::interpretExternalReach(
        200, QString(),
        QStringLiteral("{\"status\":401,\"body\":\"Sign in\"}"),
        QStringLiteral("nestdrive.myddns.me:9090"));

    QCOMPARE(result.verdict, core::ReachVerdict::Open);
}

// ── Not the owner's fault ───────────────────────────────────────────────────

void TestExternalReach::separatesTheServiceFailingFromThePortBeingShut()
{
    // Both are "no answer", which is exactly why they must not share a verdict.
    // Folding this into Filtered would send somebody to reconfigure a router that
    // was working, because a free service was down.
    const core::ReachResult result = core::interpretExternalReach(
        0, QStringLiteral("Host api.example.com not found"),
        QString(), QStringLiteral("nestdrive.myddns.me:9090"));

    QCOMPARE(result.verdict, core::ReachVerdict::ServiceFailed);

    // And it says so, rather than implying anything about the owner's network.
    QVERIFY2(result.detail.contains(QStringLiteral("says nothing about your own")),
             qPrintable(result.detail));
}

void TestExternalReach::reportsAnUnresolvableNameSeparately()
{
    // A hostname that does not resolve is not a closed port, and the remedy is on a
    // different website entirely — the DNS record, not the router.
    const core::ReachResult result = core::interpretExternalReach(
        200, QString(),
        QStringLiteral("getaddrinfo ENOTFOUND nestdrive.myddns.me"),
        QStringLiteral("nestdrive.myddns.me:9090"));

    QCOMPARE(result.verdict, core::ReachVerdict::Filtered);
    QVERIFY2(result.nextStep.contains(QStringLiteral("DNS Host")),
             qPrintable(result.nextStep));
}

void TestExternalReach::refusesToGuessFromAnUnrecognisedReply()
{
    // A service that answers 503 with its own error page. Reported as the check
    // being inconclusive rather than converted into a network verdict: inventing
    // one from an unparsed response is how a wrong diagnosis gets believed, and a
    // wrong diagnosis here costs an afternoon at a router.
    const core::ReachResult result = core::interpretExternalReach(
        503, QString(), QStringLiteral("<html>Service Unavailable</html>"),
        QStringLiteral("x:9090"));

    QCOMPARE(result.verdict, core::ReachVerdict::ServiceFailed);
}

// ── Wording from different runtimes ─────────────────────────────────────────

void TestExternalReach::recognisesRefusalsFromSeveralRuntimes()
{
    // The same event, as five different stacks describe it. Matched on the codes
    // because those are the stable part; the sentences around them are not.
    for (const auto& wording : { QStringLiteral("connect ECONNREFUSED 1.2.3.4:9090"),
                                 QStringLiteral("Connection refused"),
                                 QStringLiteral("The target machine actively refused it"),
                                 QStringLiteral("dial tcp: connection refused"),
                                 QStringLiteral("refused to connect") }) {
        const core::ReachResult result =
            core::interpretExternalReach(200, QString(), wording,
                                         QStringLiteral("x:9090"));

        QVERIFY2(result.verdict == core::ReachVerdict::Refused, qPrintable(wording));
    }
}

void TestExternalReach::recognisesTimeoutsFromSeveralRuntimes()
{
    for (const auto& wording : { QStringLiteral("connect ETIMEDOUT 1.2.3.4:9090"),
                                 QStringLiteral("Operation timed out"),
                                 QStringLiteral("ESOCKETTIMEDOUT"),
                                 QStringLiteral("request timeout") }) {
        const core::ReachResult result =
            core::interpretExternalReach(200, QString(), wording,
                                         QStringLiteral("x:9090"));

        QVERIFY2(result.verdict == core::ReachVerdict::Filtered, qPrintable(wording));
    }
}

// ── The live object ─────────────────────────────────────────────────────────

void TestExternalReach::answersImmediatelyWithNoAddress()
{
    // Answered through the signal rather than by returning, so a caller never has to
    // check first and never waits for a result that is not coming.
    core::ExternalReachCheck check;
    QSignalSpy               done(&check, &core::ExternalReachCheck::finished);

    check.start(QString(), 9090);

    QCOMPARE(done.count(), 1);
    QVERIFY(!check.isRunning());
}

void TestExternalReach::runsAgainstAStandInService()
{
    // The reason the service is injectable rather than compiled in: this runs the
    // real request path with no internet, against a stand-in that answers the way a
    // fetching service does — a 200 whose body describes a failed connection.
    QTcpServer service;
    QVERIFY(service.listen(QHostAddress::LocalHost, 0));

    QByteArray requested;

    connect(&service, &QTcpServer::newConnection, &service, [&service, &requested]() {
        QTcpSocket* client = service.nextPendingConnection();

        connect(client, &QTcpSocket::readyRead, client, [client, &requested]() {
            requested += client->readAll();

            if (!requested.contains("\r\n\r\n"))
                return;

            const QByteArray body = "connect ECONNREFUSED 203.0.113.5:9090";

            client->write("HTTP/1.1 200 OK\r\nContent-Length: "
                          + QByteArray::number(body.size())
                          + "\r\nConnection: close\r\n\r\n" + body);
            client->flush();
            client->disconnectFromHost();
        });
    });

    core::ExternalReachCheck check;
    check.setServiceTemplate(QStringLiteral("http://127.0.0.1:%1/fetch?quest=%%1")
                                 .arg(service.serverPort()));

    QSignalSpy done(&check, &core::ExternalReachCheck::finished);
    check.start(QStringLiteral("nestdrive.myddns.me"), 9090);

    QVERIFY(done.wait(20'000));
    QCOMPARE(done.count(), 1);

    const auto result = done.first().at(0).value<core::ReachResult>();
    QCOMPARE(result.verdict, core::ReachVerdict::Refused);

    // The target was passed on percent-encoded, so a service template carrying
    // further parameters after it would not have them swallowed by the URL.
    QVERIFY2(requested.contains("http%3A%2F%2Fnestdrive.myddns.me%3A9090%2F"),
             requested.left(200).constData());

    QVERIFY(!check.isRunning());
}

void TestExternalReach::everyVerdictHasAName()
{
    // Logged and asserted on, so each has to be distinct and none may be empty.
    QSet<QString> names;

    for (const auto verdict : { core::ReachVerdict::Unchecked,
                                core::ReachVerdict::Open,
                                core::ReachVerdict::Refused,
                                core::ReachVerdict::Filtered,
                                core::ReachVerdict::NoAddress,
                                core::ReachVerdict::ServiceFailed }) {
        const QString name = core::reachVerdictName(verdict);
        QVERIFY(!name.isEmpty());
        names << name;
    }

    QCOMPARE(names.size(), 6);
}

QTEST_MAIN(TestExternalReach)
#include "tst_externalreach.moc"
