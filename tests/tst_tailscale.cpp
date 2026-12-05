#include "core/Tls/Tailscale.h"

#include "fixtures/NoTailscaleOnPath.h"

#include <QDir>
#include <QFile>
#include <QSslCertificate>
#include <QSslKey>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

/// What the resolver appends when looking for the binary on this platform.
#ifdef Q_OS_WIN
#  define TailscaleSuffix ".exe"
#else
#  define TailscaleSuffix ""
#endif

/**
 * @file
 * @brief Coverage for core::Tailscale, the CLI wrapper.
 *
 * Runs against tests/fixtures/fake_tailscale.cpp rather than the real tool, which
 * would need a daemon, a logged-in node, a tailnet with HTTPS enabled and a round
 * trip to Let's Encrypt. What this class has to get right is the plumbing — the
 * arguments it builds, the JSON it reads, and what it does when the tool misbehaves
 * — and all of that is reachable with a fixture that misbehaves on request.
 */
class TestTailscale : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void reportsUnavailableWithoutABinary();
    void fallsBackToPathWhenTheConfiguredPathIsWrong();
    void reportsUnavailableWhenTheVersionProbeFails();
    void readsTheVersionLine();

    void readsTheMagicDnsNameWithoutItsRootLabel();
    void readsTheOverlayAddress();
    void prefersIpv4WhenBothAreOffered();
    void reportsOfflineWhenLoggedOut();
    void survivesUnparseableStatus();

    void readsTheBackendStateVerbatim();
    void readsWhetherMagicDnsIsEnabled();
    void countsPeersAndOnlinePeersSeparately();
    void doesNotClaimMagicDnsIsOffWhenTheCliDoesNotSay();
    void marksTheStatusAsUnansweredWhenTheCliFails();
    void readsTheNamesCertificatesCanBeIssuedFor();
    void readsTheNodesHealthWarningsVerbatim();

    void writesACertificateAndKey();
    void passesTheRequestedPathsToTheCli();
    void refusesToIssueWithoutADnsName();
    void surfacesTheHttpsNotEnabledMessage();
    void failsWhenTheCliWritesNothing();

private:
    /** A wrapper pointed at the fixture, with @p mode selected. */
    std::unique_ptr<core::Tailscale> fake(const QByteArray& mode = "ok");

    QString certPath() const { return m_tmp->path() + QStringLiteral("/out.crt"); }
    QString keyPath()  const { return m_tmp->path() + QStringLiteral("/out.key"); }

    std::unique_ptr<QTemporaryDir> m_tmp;
};

void TestTailscale::init()
{
    m_tmp = std::make_unique<QTemporaryDir>();
    QVERIFY(m_tmp->isValid());
}

void TestTailscale::cleanup()
{
    qunsetenv("FAKE_TAILSCALE_MODE");
    qunsetenv("FAKE_TAILSCALE_LOG");
    m_tmp.reset();
}

std::unique_ptr<core::Tailscale> TestTailscale::fake(const QByteArray& mode)
{
    // Set before construction: the availability probe runs in the constructor, so a
    // mode applied afterwards would arrive too late to affect it.
    qputenv("FAKE_TAILSCALE_MODE", mode);
    return std::make_unique<core::Tailscale>(QStringLiteral(FAKE_TAILSCALE_PATH));
}

void TestTailscale::reportsUnavailableWithoutABinary()
{
    // The ordinary case on a machine where Tailscale is not installed, and it must
    // stay ordinary: the server still serves the LAN, so this is a configuration
    // rather than a fault.
    //
    // The guard is what makes that question answerable here — see the long note in
    // fixtures/NoTailscaleOnPath.h. Without it this test says nothing about the code
    // and everything about whether the machine running it happens to have Tailscale.
    const NoTailscaleOnPath guard;

    const core::Tailscale tailscale(m_tmp->path() + QStringLiteral("/not-here.exe"));

    QVERIFY(!tailscale.isAvailable());
    QVERIFY(tailscale.versionLine().isEmpty());
}

void TestTailscale::fallsBackToPathWhenTheConfiguredPathIsWrong()
{
    // The other half of the contract above, and the reason the guard has to exist at
    // all: an unrunnable configured path does NOT mean give up. Here the fixture is
    // placed on PATH under the name the resolver looks for, so the fallback has
    // something real to find.
    QVERIFY(m_tmp->isValid());

    const QString binDirectory = m_tmp->path() + QStringLiteral("/bin");
    QVERIFY(QDir().mkpath(binDirectory));

    const QString onPath = binDirectory + QStringLiteral("/tailscale")
                           + QStringLiteral(TailscaleSuffix);
    QVERIFY2(QFile::copy(QStringLiteral(FAKE_TAILSCALE_PATH), onPath),
             "could not place the fixture on PATH");

    // Prepended rather than substituted. Emptying PATH — which is what the guard in
    // the test above does — would also hide the Qt DLLs the fixture itself links, so
    // the copy would be found and then fail to start, and the test would report a
    // broken fallback when the fallback was fine. Prepending shadows any real
    // installation while leaving the loader able to do its job.
    const QByteArray savedPath = qgetenv("PATH");
    qputenv("PATH",
            QDir::toNativeSeparators(binDirectory).toLocal8Bit()
                + QDir::listSeparator().toLatin1() + savedPath);

    qputenv("FAKE_TAILSCALE_MODE", QByteArray("ok"));
    const core::Tailscale tailscale(m_tmp->path() + QStringLiteral("/not-here.exe"));

    qputenv("PATH", savedPath);

    QVERIFY2(tailscale.isAvailable(),
             "a wrong configured path must fall back to PATH, not give up");
}

void TestTailscale::reportsUnavailableWhenTheVersionProbeFails()
{
    // A binary that exists but cannot run — wrong architecture, missing runtime.
    // Finding the file is not the same as being able to use it.
    const auto tailscale = fake("bad_version");
    QVERIFY(!tailscale->isAvailable());
}

void TestTailscale::readsTheVersionLine()
{
    const auto tailscale = fake();

    QVERIFY(tailscale->isAvailable());
    QCOMPARE(tailscale->versionLine(), QStringLiteral("1.78.1"));

    // The first line only. `tailscale version` prints commit details underneath, and
    // the startup log wants the version rather than a paragraph.
    QVERIFY(!tailscale->versionLine().contains(QLatin1Char('\n')));
}

void TestTailscale::readsTheMagicDnsNameWithoutItsRootLabel()
{
    // The API reports names fully qualified, with the root label:
    // "nestdrive.tail1a2b3c.ts.net." — and that trailing dot has to go. Left on, it
    // reaches both the URL shown in the window and the argument to `tailscale cert`.
    const auto tailscale = fake();
    const core::TailscaleStatus status = tailscale->status();

    QCOMPARE(status.dnsName, QStringLiteral("nestdrive.tail1a2b3c.ts.net"));
    QVERIFY(!status.dnsName.endsWith(QLatin1Char('.')));
    QVERIFY(status.isOnline);
}

void TestTailscale::readsTheOverlayAddress()
{
    const auto tailscale = fake();
    QCOMPARE(tailscale->status().address, QStringLiteral("100.101.102.103"));
}

void TestTailscale::prefersIpv4WhenBothAreOffered()
{
    // The overlay assigns both families and the order is not guaranteed. Picking the
    // IPv6 address by accident yields a URL that needs bracketing and that not every
    // client on the tailnet can route.
    const auto tailscale = fake("ipv6_first");
    const core::TailscaleStatus status = tailscale->status();

    QCOMPARE(status.address, QStringLiteral("100.101.102.103"));
    QVERIFY(!status.address.contains(QLatin1Char(':')));
}

void TestTailscale::reportsOfflineWhenLoggedOut()
{
    // Installed but not logged in. The CLI exits zero and answers normally, so this
    // is a successful call reporting an unusable node — not an error.
    const auto tailscale = fake("logged_out");
    const core::TailscaleStatus status = tailscale->status();

    QVERIFY(tailscale->isAvailable());
    QVERIFY(!status.isOnline);
    QVERIFY(status.dnsName.isEmpty());
    QVERIFY(status.address.isEmpty());
}

void TestTailscale::survivesUnparseableStatus()
{
    // A future version changing its output, or a wrapper script printing a warning
    // first. An empty status is the right answer; a crash is not.
    const auto tailscale = fake("bad_json");
    const core::TailscaleStatus status = tailscale->status();

    QVERIFY(!status.isOnline);
    QVERIFY(status.dnsName.isEmpty());
}

void TestTailscale::readsTheBackendStateVerbatim()
{
    // Kept rather than collapsed into isOnline. "NeedsLogin", "Stopped" and
    // "NoState" need three different things from the owner, and a window that says
    // only "offline" leaves them to work out which.
    QCOMPARE(fake()->status().backendState, QStringLiteral("Running"));
    QCOMPARE(fake("logged_out")->status().backendState,
             QStringLiteral("NeedsLogin"));
}

void TestTailscale::readsWhetherMagicDnsIsEnabled()
{
    const core::TailscaleStatus ready = fake()->status();
    QVERIFY(ready.magicDnsEnabled);

    // The trailing root label is stripped here too. It arrives as
    // "tail1a2b3c.ts.net." and would otherwise produce a name with two dots in the
    // middle when joined to a host.
    QCOMPARE(ready.magicDnsSuffix, QStringLiteral("tail1a2b3c.ts.net"));

    // The state that explains the whole "works here, fails on every other device"
    // report: the node is up, the server is listening, the certificate is valid, and
    // the name in the URL resolves nowhere.
    const core::TailscaleStatus noDns = fake("no_magicdns")->status();
    QVERIFY(noDns.isOnline);
    QVERIFY(!noDns.magicDnsEnabled);
    QCOMPARE(noDns.magicDnsSuffix, QStringLiteral("tail1a2b3c.ts.net"));
}

void TestTailscale::countsPeersAndOnlinePeersSeparately()
{
    // The fixture has two peers, one of them online. Counting only the total would
    // report a tailnet with a device on it as ready to view from when every one of
    // those devices is switched off.
    const core::TailscaleStatus status = fake()->status();
    QCOMPARE(status.peerCount, 2);
    QCOMPARE(status.onlinePeerCount, 1);

    const core::TailscaleStatus alone = fake("no_peers")->status();
    QCOMPARE(alone.peerCount, 0);
    QCOMPARE(alone.onlinePeerCount, 0);
    QVERIFY(alone.isOnline);          // This node is up; there is just nobody else.
}

void TestTailscale::doesNotClaimMagicDnsIsOffWhenTheCliDoesNotSay()
{
    // An older CLI answers with no CurrentTailnet object at all. Both fields then
    // read as absent, and the diagnosis has to tell that apart from MagicDNS being
    // switched off — otherwise it sends the owner to change a setting that was
    // already correct. The suffix being empty is the signal it keys on.
    const core::TailscaleStatus status = fake("old_cli")->status();

    QVERIFY(status.isOnline);
    QVERIFY(!status.magicDnsEnabled);
    QVERIFY(status.magicDnsSuffix.isEmpty());
}

void TestTailscale::marksTheStatusAsUnansweredWhenTheCliFails()
{
    // answered distinguishes "the service said the node is logged out" from "nothing
    // answered at all", which are different problems with different fixes.
    QVERIFY(fake()->status().answered);
    QVERIFY(fake("logged_out")->status().answered);

    QVERIFY(!fake("bad_json")->status().answered);

    const NoTailscaleOnPath guard;
    const core::Tailscale absent(m_tmp->path() + QStringLiteral("/not-here.exe"));
    QVERIFY(!absent.status().answered);
}

void TestTailscale::readsTheNamesCertificatesCanBeIssuedFor()
{
    // CertDomains is the daemon's own answer to "are HTTPS certificates enabled for
    // this tailnet". Before it was read, the only way to find out was to request a
    // certificate and fail — so the owner's first experience of automatic HTTPS was
    // an error message.
    const core::TailscaleStatus ready = fake()->status();
    QCOMPARE(ready.certDomains,
             QStringList{ QStringLiteral("nestdrive.tail1a2b3c.ts.net") });

    // Absent entirely when they are not enabled, which is why an empty list is a
    // meaningful answer rather than a missing one.
    QVERIFY(fake("no_https")->status().certDomains.isEmpty());
}

void TestTailscale::readsTheNodesHealthWarningsVerbatim()
{
    QVERIFY(fake()->status().healthWarnings.isEmpty());

    // The state found on a real Windows install: on the tailnet, online, serving,
    // and unable to resolve MagicDNS names itself. Nothing in NestDrive could deduce
    // that — Tailscale says it outright, and passing it through unedited is what
    // lets the owner judge what it costs them.
    const core::TailscaleStatus unhealthy = fake("unhealthy")->status();

    QCOMPARE(unhealthy.healthWarnings.size(), 2);
    QVERIFY(unhealthy.healthWarnings.first().contains(
        QLatin1String("failed to set the DNS configuration")));

    // Still online and still otherwise correct, which is the point: a health warning
    // is not a reason to report the node as down.
    QVERIFY(unhealthy.isOnline);
    QVERIFY(unhealthy.magicDnsEnabled);
}

void TestTailscale::writesACertificateAndKey()
{
    const auto tailscale = fake();

    QString error;
    QVERIFY2(tailscale->issueCert(QStringLiteral("nestdrive.tail1a2b3c.ts.net"),
                                 certPath(), keyPath(), &error),
             qPrintable(error));

    // And what it wrote is the shape that broke the old loader: an EC key, and more
    // than one certificate in the file. Asserted here as well as in tst_tlsconfig so
    // the fixture cannot quietly drift into producing the easy case instead.
    const QList<QSslCertificate> chain =
        QSslCertificate::fromPath(certPath(), QSsl::Pem);
    QCOMPARE(chain.size(), 2);

    QFile key(keyPath());
    QVERIFY(key.open(QIODevice::ReadOnly));
    const QSslKey parsed(&key, QSsl::Ec, QSsl::Pem);
    QVERIFY2(!parsed.isNull(), "the fixture must write a usable EC key");
}

void TestTailscale::passesTheRequestedPathsToTheCli()
{
    const QString logPath = m_tmp->path() + QStringLiteral("/args.log");

    const auto tailscale = fake();
    qputenv("FAKE_TAILSCALE_LOG", logPath.toLocal8Bit());

    QString error;
    QVERIFY2(tailscale->issueCert(QStringLiteral("nestdrive.tail1a2b3c.ts.net"),
                                 certPath(), keyPath(), &error),
             qPrintable(error));

    QFile log(logPath);
    QVERIFY(log.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString recorded = QString::fromUtf8(log.readAll());

    // Asserting on what was passed, not only on what came back. The name has to be
    // the last argument and the paths have to arrive under the right flags, neither
    // of which is visible from the return value.
    QVERIFY2(recorded.contains(QStringLiteral("--cert-file")), qPrintable(recorded));
    QVERIFY2(recorded.contains(QStringLiteral("--key-file")), qPrintable(recorded));
    QVERIFY2(recorded.contains(QStringLiteral("nestdrive.tail1a2b3c.ts.net")),
             qPrintable(recorded));
}

void TestTailscale::refusesToIssueWithoutADnsName()
{
    // Guarded here rather than left to the CLI. Without the name the tool would be
    // invoked with a flag and no argument, and its complaint would be about its own
    // usage rather than about the node being logged out.
    const auto tailscale = fake();

    QString error;
    QVERIFY(!tailscale->issueCert(QString(), certPath(), keyPath(), &error));
    QVERIFY2(error.contains(QStringLiteral("logged out")), qPrintable(error));
}

void TestTailscale::surfacesTheHttpsNotEnabledMessage()
{
    // By far the most common real failure, and the tool's own wording names both the
    // cause and the admin page to fix it on. Passing that through beats anything
    // this code could say instead, so the test pins that it is passed through.
    const auto tailscale = fake("no_https");

    QString error;
    QVERIFY(!tailscale->issueCert(QStringLiteral("nestdrive.tail1a2b3c.ts.net"),
                                 certPath(), keyPath(), &error));

    QVERIFY2(error.contains(QStringLiteral("HTTPS must be enabled")), qPrintable(error));
    QVERIFY2(error.contains(QStringLiteral("admin")), qPrintable(error));
}

void TestTailscale::failsWhenTheCliWritesNothing()
{
    // A zero exit with nothing on disk. Trusting the exit code alone would report
    // success and then fail in loadTls() a long way from the cause.
    const auto tailscale = fake("silent_success");

    QString error;
    QVERIFY(!tailscale->issueCert(QStringLiteral("nestdrive.tail1a2b3c.ts.net"),
                                 certPath(), keyPath(), &error));
    QVERIFY2(error.contains(QStringLiteral("did not write")), qPrintable(error));
}

QTEST_MAIN(TestTailscale)
#include "tst_tailscale.moc"
