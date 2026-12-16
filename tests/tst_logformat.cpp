#include "core/Diagnostics/LogFormat.h"

#include <QtTest>

/**
 * @file
 * @brief Coverage for what a log line contains and what it must never contain.
 *
 * The sink is tested separately, in tst_logger. Everything here is a pure function,
 * and the split is the point: a test can assert that a password never reaches a line
 * without opening a file, taking a lock or starting a timer.
 *
 * Three of these guard against a specific, quiet failure:
 *
 *   - a qDebug recorded at Normal detail is how an installed build comes to write a
 *     line per HTTP request, which is the only plausible source of real disk pressure
 *   - an unredacted credential is how "Export Diagnostics" becomes a way to publish
 *     the owner's mail password rather than merely record it
 *   - a newline inside a message is how one record becomes two and the viewer's tail
 *     starts showing fragments
 */
class TestLogFormat : public QObject
{
    Q_OBJECT

private slots:
    // ── Level filtering ───────────────────────────────────────────────────
    void keepsEverythingFromInfoUpward();
    void dropsDebugUnlessVerboseIsAskedFor();

    // ── Redaction ─────────────────────────────────────────────────────────
    void redactsAPasswordAndKeepsItsName();
    void redactsTheHttpCredentialSchemes();
    void redactsTheSmtpAuthenticationLine();
    void redactsACookie();
    void redactsAPasswordInsideAUrl();
    void leavesOrdinaryTextAlone();

    // ── Line layout ───────────────────────────────────────────────────────
    void laysOutTheTimestampLevelAndMessage();
    void includesALocationOnlyWhenGivenOne();
    void foldsANewlineSoOneMessageStaysOneLine();
    void appliesRedactionToTheFinishedLine();

    // ── Rotation ──────────────────────────────────────────────────────────
    void rollsOverOnlyWhenTheCapWouldBeExceeded();
    void neverRollsOverAnEmptyFile();
};

// ── Level filtering ─────────────────────────────────────────────────────────

void TestLogFormat::keepsEverythingFromInfoUpward()
{
    for (const auto detail : { core::LogDetail::Normal, core::LogDetail::Verbose }) {
        QVERIFY(core::shouldRecord(QtInfoMsg, detail));
        QVERIFY(core::shouldRecord(QtWarningMsg, detail));
        QVERIFY(core::shouldRecord(QtCriticalMsg, detail));
        QVERIFY(core::shouldRecord(QtFatalMsg, detail));
    }
}

void TestLogFormat::dropsDebugUnlessVerboseIsAskedFor()
{
    // The load-bearing assertion of the whole design. With this rule, the steady-state
    // volume is a few lines a minute and a plain buffered file is sufficient; without
    // it, an installed build writes a line per request and would need a bounded queue,
    // a writer thread and a policy for which messages to discard.
    QVERIFY(!core::shouldRecord(QtDebugMsg, core::LogDetail::Normal));
    QVERIFY(core::shouldRecord(QtDebugMsg, core::LogDetail::Verbose));
}

// ── Redaction ───────────────────────────────────────────────────────────────

void TestLogFormat::redactsAPasswordAndKeepsItsName()
{
    const QString cleaned =
        core::redactSecrets(QStringLiteral("GET /nic/update?hostname=x&password=hunter2"));

    QVERIFY2(!cleaned.contains(QStringLiteral("hunter2")), qPrintable(cleaned));

    // The name stays. "password=[redacted]" tells a reader that a password was in the
    // request and where; removing the whole token would hide the shape of the request
    // as well as its secret, and the shape is often the thing being debugged.
    QVERIFY2(cleaned.contains(QStringLiteral("password=[redacted]")), qPrintable(cleaned));
    QVERIFY2(cleaned.contains(QStringLiteral("hostname=x")), qPrintable(cleaned));

    // The other spellings, and a colon separator, which is how a settings dump reads.
    for (const QString& text : { QStringLiteral("passwd=abc123xyz"),
                                 QStringLiteral("pwd=abc123xyz"),
                                 QStringLiteral("token: abc123xyz"),
                                 QStringLiteral("api_key=abc123xyz"),
                                 QStringLiteral("apikey=abc123xyz"),
                                 QStringLiteral("secret=abc123xyz") }) {
        QVERIFY2(!core::redactSecrets(text).contains(QStringLiteral("abc123xyz")),
                 qPrintable(core::redactSecrets(text)));
    }
}

void TestLogFormat::redactsTheHttpCredentialSchemes()
{
    // Matched on the scheme word rather than the header name, so an Authorization
    // value logged on its own — which is what happens when somebody prints one header
    // — is still caught.
    const QString basic = core::redactSecrets(
        QStringLiteral("Authorization: Basic MXgxN3k5YTpaNzU2WjFWcDFwR3o="));

    QVERIFY2(!basic.contains(QStringLiteral("MXgxN3k5YTpaNzU2WjFWcDFwR3o=")),
             qPrintable(basic));
    QVERIFY2(basic.contains(QStringLiteral("Basic [redacted]")), qPrintable(basic));

    const QString bearer =
        core::redactSecrets(QStringLiteral("Bearer eyJhbGciOiJIUzI1NiJ9.abc.def"));

    QVERIFY2(!bearer.contains(QStringLiteral("eyJhbGciOiJIUzI1NiJ9")), qPrintable(bearer));
}

void TestLogFormat::redactsTheSmtpAuthenticationLine()
{
    // AUTH PLAIN is base64 of a NUL-separated triple and so contains the mail password
    // in full. SmtpClient does not log its conversation today; this is what makes
    // adding that safe rather than a decision to revisit.
    const QString cleaned =
        core::redactSecrets(QStringLiteral("> AUTH PLAIN AG93bmVyQHgLmNvbQBzZWNyZXQ="));

    QVERIFY2(!cleaned.contains(QStringLiteral("AG93bmVyQHgLmNvbQBzZWNyZXQ=")),
             qPrintable(cleaned));
    QVERIFY2(cleaned.contains(QStringLiteral("AUTH PLAIN [redacted]")), qPrintable(cleaned));

    const QString login = core::redactSecrets(QStringLiteral("AUTH LOGIN dXNlcm5hbWU="));
    QVERIFY2(!login.contains(QStringLiteral("dXNlcm5hbWU=")), qPrintable(login));
}

void TestLogFormat::redactsACookie()
{
    // A session cookie is a credential for as long as it is valid, so a log holding
    // one can be replayed.
    const QString cleaned = core::redactSecrets(
        QStringLiteral("Cookie: nestdrive_session=9f3a2b1c8d; Path=/"));

    QVERIFY2(!cleaned.contains(QStringLiteral("9f3a2b1c8d")), qPrintable(cleaned));

    const QString set = core::redactSecrets(
        QStringLiteral("Set-Cookie: nestdrive_session=deadbeef; HttpOnly"));

    QVERIFY2(!set.contains(QStringLiteral("deadbeef")), qPrintable(set));
}

void TestLogFormat::redactsAPasswordInsideAUrl()
{
    // How a password reaches a log without anybody deciding to put it there:
    // QNetworkReply::errorString() quotes the URL it was given.
    const QString cleaned = core::redactSecrets(
        QStringLiteral("Error on https://1x17y9a:Z756Z1Vp1pGz@dynupdate.no-ip.com/nic/update"));

    QVERIFY2(!cleaned.contains(QStringLiteral("Z756Z1Vp1pGz")), qPrintable(cleaned));

    // The host and the user survive, because both are needed to tell which account
    // and which service the failure was about.
    QVERIFY2(cleaned.contains(QStringLiteral("dynupdate.no-ip.com")), qPrintable(cleaned));
    QVERIFY2(cleaned.contains(QStringLiteral("1x17y9a")), qPrintable(cleaned));
}

void TestLogFormat::leavesOrdinaryTextAlone()
{
    // The other half of redaction, and the half that goes wrong silently: a pattern
    // that is too eager quietly removes the content of the log instead of its secrets.
    const QStringList untouched = {
        QStringLiteral("[DDNS] No-IP response: nochg 117.192.33.76"),
        QStringLiteral("[Server] On this network: 192.168.1.3 port 9090"),
        QStringLiteral("[TLS] Backend: openssl (available: openssl, cert-only)"),
        QStringLiteral("[HTTP] Listening on 0.0.0.0 port 9090 | workers: 4 | TLS: on"),
        QStringLiteral("Password protection is on for this share"),
    };

    for (const QString& text : untouched)
        QCOMPARE(core::redactSecrets(text), text);
}

// ── Line layout ─────────────────────────────────────────────────────────────

void TestLogFormat::laysOutTheTimestampLevelAndMessage()
{
    const QDateTime when(QDate(2026, 12, 16), QTime(9, 14, 22, 123));

    const QString line =
        core::formatLogLine(QtWarningMsg, QStringLiteral("[DDNS] something"), when);

    // Fixed by a test rather than by whatever Qt's default happens to be, because the
    // one occasion this file is most wanted is when its timestamps have to be lined up
    // against the Windows event log.
    QCOMPARE(line, QStringLiteral("2026-12-16 09:14:22.123 WARN  [DDNS] something"));
}

void TestLogFormat::includesALocationOnlyWhenGivenOne()
{
    const QDateTime when(QDate(2026, 12, 16), QTime(9, 14, 22, 123));

    const QString without =
        core::formatLogLine(QtInfoMsg, QStringLiteral("started"), when);
    QVERIFY2(!without.contains(QLatin1Char('(')), qPrintable(without));

    const QString with = core::formatLogLine(
        QtWarningMsg, QStringLiteral("failed"), when, QStringLiteral("Upnp.cpp:206"));
    QVERIFY2(with.endsWith(QStringLiteral("(Upnp.cpp:206)")), qPrintable(with));
}

void TestLogFormat::foldsANewlineSoOneMessageStaysOneLine()
{
    // The multi-line messages are real: DdnsUpdater::onHostnameResolved builds a
    // four-paragraph explanation and emits it as one qWarning. Written raw, that is
    // four records as far as every reader of this file is concerned — including
    // Logger::tail(), which would then show three fragments with no timestamp.
    const QDateTime when(QDate(2026, 12, 16), QTime(9, 14, 22, 123));

    const QString line = core::formatLogLine(
        QtWarningMsg, QStringLiteral("first\nsecond\r\nthird"), when);

    QVERIFY2(!line.contains(QLatin1Char('\n')), qPrintable(line));
    QVERIFY2(!line.contains(QLatin1Char('\r')), qPrintable(line));

    // Folded rather than dropped: all three parts still read.
    QVERIFY2(line.contains(QStringLiteral("first")), qPrintable(line));
    QVERIFY2(line.contains(QStringLiteral("second")), qPrintable(line));
    QVERIFY2(line.contains(QStringLiteral("third")), qPrintable(line));
}

void TestLogFormat::appliesRedactionToTheFinishedLine()
{
    // Belt and braces. record() could have been written to redact before formatting,
    // and then a caller that formats directly would bypass it — so the guarantee is
    // placed on the function that produces the thing written to disk.
    const QString line = core::formatLogLine(
        QtInfoMsg, QStringLiteral("sending password=hunter2"),
        QDateTime(QDate(2026, 12, 16), QTime(9, 14, 22, 123)));

    QVERIFY2(!line.contains(QStringLiteral("hunter2")), qPrintable(line));
}

// ── Rotation ────────────────────────────────────────────────────────────────

void TestLogFormat::rollsOverOnlyWhenTheCapWouldBeExceeded()
{
    QVERIFY(!core::needsRotation(1000, 100, 2000));
    QVERIFY(!core::needsRotation(1900, 100, 2000));   // exactly at the cap
    QVERIFY(core::needsRotation(1901, 100, 2000));

    // A cap of zero or less means no cap, which is what a configuration mistake
    // should produce rather than a file that rolls over on every write.
    QVERIFY(!core::needsRotation(5000, 5000, 0));
    QVERIFY(!core::needsRotation(5000, 5000, -1));
}

void TestLogFormat::neverRollsOverAnEmptyFile()
{
    // Without this, a single message larger than the cap rotates the file on every
    // write and destroys the history it is meant to be keeping — each rotation
    // leaving a fresh empty file that immediately rotates again.
    QVERIFY(!core::needsRotation(0, 10'000, 2000));
}

QTEST_MAIN(TestLogFormat)
#include "tst_logformat.moc"
