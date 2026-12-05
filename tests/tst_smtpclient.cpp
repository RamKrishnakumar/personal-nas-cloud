#include "core/Notify/SmtpClient.h"

#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

/**
 * @file
 * @brief Coverage for sending mail: the line protocol, and the whole conversation.
 *
 * Qt has no SMTP client, so this one is hand-written, and the parts that are easy to
 * get subtly wrong are pure functions tested on their own: doubling a full stop at
 * the start of a line, encoding a subject that is not ASCII, and telling a
 * continuation line of a capability list from the line that ends it.
 *
 * Each of those fails in a way no casual test produces. A body whose line happens to
 * begin with a full stop is truncated there and the remainder is read as commands. A
 * newline in a subject is header injection. Acting on the first line of a multi-line
 * reply puts a command on the wire while the server is still mid-sentence.
 *
 * Above them the suite drives the real client through a scripted server, because the
 * state machine is where the ordering lives and no amount of unit-testing the pieces
 * would catch a step issued out of turn.
 */
class TestSmtpClient : public QObject
{
    Q_OBJECT

private slots:
    // ── Line protocol ─────────────────────────────────────────────────────
    void doublesAFullStopAtTheStartOfALine();
    void leavesOtherFullStopsAlone();
    void passesAnAsciiHeaderThrough();
    void encodesANonAsciiHeader();
    void encodesANewlineOutOfAHeader();
    void readsAReplyCode();
    void tellsAContinuationFromAFinalLine();

    // ── Message ───────────────────────────────────────────────────────────
    void buildsTheRequiredHeaders();
    void bodySurvivesTheRoundTrip();
    void wrapsTheEncodedBody();

    // ── Refusals that need no server ──────────────────────────────────────
    void refusesAnUnconfiguredAccount();
    void refusesWithNoRecipient();

    // ── The whole conversation ────────────────────────────────────────────
    void deliversAMessage();
    void usesLoginWhenPlainIsNotOffered();
    void reportsTheServersRefusalVerbatim();
    void dotStuffingSurvivesTheWire();
};

namespace {

/**
 * A scripted mail server, enough of one to hold a complete conversation.
 *
 * Built rather than mocked for the same reason fake_tailscale is: the client has to
 * talk to something that answers in the real shape, including a multi-line
 * capability list, or the parts of it that handle that shape are never run.
 *
 * Plain text, no TLS. The encryption is Qt's and is not what these tests are about;
 * the ordering of the eight steps is.
 */
class FakeSmtp
{
public:
    bool listen() { return m_server.listen(QHostAddress::LocalHost, 0); }
    quint16 port() const { return m_server.serverPort(); }

    /// Replaces the reply to the password, so a rejection can be tested.
    void setAuthReply(const QByteArray& reply) { m_authReply = reply; }

    /// When false, only AUTH LOGIN is advertised, which forces the other mechanism.
    void setOfferPlain(bool offer) { m_offerPlain = offer; }

    QStringList commands() const { return m_commands; }

    /// What arrived between DATA and the terminating full stop, already un-stuffed.
    QByteArray received() const { return m_received; }

    FakeSmtp()
    {
        QObject::connect(&m_server, &QTcpServer::newConnection, &m_server, [this] {
            m_client = m_server.nextPendingConnection();
            reply("220 fake.example ESMTP ready");

            QObject::connect(m_client, &QTcpSocket::readyRead, m_client,
                             [this] { drain(); });
        });
    }

private:
    void drain()
    {
        m_buffer += m_client->readAll();

        while (true) {
            const qsizetype end = m_buffer.indexOf('\n');
            if (end < 0)
                return;

            QByteArray line = m_buffer.left(end);
            m_buffer.remove(0, end + 1);

            if (line.endsWith('\r'))
                line.chop(1);

            handle(line);
        }
    }

    void handle(const QByteArray& line)
    {
        if (m_inData) {
            if (line == ".") {
                m_inData = false;
                reply("250 2.0.0 Ok: queued as 12345");
                return;
            }

            // Un-stuffed, as a real server does. Without this the test could not
            // tell a correctly escaped body from a doubly escaped one.
            m_received += (line.startsWith('.') ? line.mid(1) : line) + "\n";
            return;
        }

        m_commands << QString::fromUtf8(line);

        const QByteArray upper = line.toUpper();

        if (upper.startsWith("EHLO")) {
            // Multi-line on purpose: the client must act on the last line only.
            m_client->write("250-fake.example\r\n");
            m_client->write("250-SIZE 35882577\r\n");
            m_client->write(m_offerPlain ? "250 AUTH PLAIN LOGIN\r\n"
                                         : "250 AUTH LOGIN\r\n");
            m_client->flush();
            return;
        }

        if (upper.startsWith("AUTH PLAIN")) {
            reply(m_authReply);
            return;
        }

        if (upper.startsWith("AUTH LOGIN")) {
            m_loginStep = 1;
            reply("334 VXNlcm5hbWU6");
            return;
        }

        if (m_loginStep == 1) {
            m_loginStep = 2;
            reply("334 UGFzc3dvcmQ6");
            return;
        }

        if (m_loginStep == 2) {
            m_loginStep = 0;
            reply(m_authReply);
            return;
        }

        if (upper.startsWith("MAIL FROM")) {
            reply("250 2.1.0 Ok");
            return;
        }

        if (upper.startsWith("RCPT TO")) {
            reply("250 2.1.5 Ok");
            return;
        }

        if (upper.startsWith("DATA")) {
            m_inData = true;
            reply("354 End data with <CR><LF>.<CR><LF>");
            return;
        }

        if (upper.startsWith("QUIT")) {
            reply("221 2.0.0 Bye");
            return;
        }

        reply("500 5.5.2 Unrecognised command");
    }

    void reply(const QByteArray& text)
    {
        if (!m_client)
            return;

        m_client->write(text + "\r\n");
        m_client->flush();
    }

    QTcpServer  m_server;
    QTcpSocket* m_client = nullptr;

    QByteArray  m_buffer;
    QByteArray  m_received;
    QStringList m_commands;

    QByteArray m_authReply  = QByteArrayLiteral("235 2.7.0 Authentication successful");
    bool       m_offerPlain = true;
    bool       m_inData     = false;
    int        m_loginStep  = 0;
};

/// An account pointed at a FakeSmtp on localhost.
core::SmtpAccount accountFor(quint16 port)
{
    core::SmtpAccount account;
    account.host        = QStringLiteral("127.0.0.1");
    account.port        = port;
    account.security    = core::smtp::Security::None;
    account.username    = QStringLiteral("owner@example.com");
    account.password    = QStringLiteral("app-password");
    account.fromAddress = QStringLiteral("owner@example.com");
    return account;
}

/// Splits a received message into its headers and its decoded body.
QString decodeBody(const QByteArray& message)
{
    const qsizetype split = message.indexOf("\n\n");
    if (split < 0)
        return {};

    QByteArray encoded = message.mid(split + 2);
    encoded.replace('\n', "");
    encoded.replace('\r', "");

    return QString::fromUtf8(QByteArray::fromBase64(encoded));
}

} // namespace

// ── Line protocol ───────────────────────────────────────────────────────────

void TestSmtpClient::doublesAFullStopAtTheStartOfALine()
{
    // RFC 5321 §4.5.2. Without this the message ends at that line and everything
    // after it is interpreted as SMTP commands — silently, and only for bodies that
    // happen to contain such a line.
    QCOMPARE(core::smtp::dotStuff(QByteArrayLiteral(".hidden\r\n")),
             QByteArrayLiteral("..hidden\r\n"));

    QCOMPARE(core::smtp::dotStuff(QByteArrayLiteral("one\n.two\nthree\n")),
             QByteArrayLiteral("one\n..two\nthree\n"));

    // The exact sequence that would otherwise terminate the message early.
    QCOMPARE(core::smtp::dotStuff(QByteArrayLiteral("a\r\n.\r\nb\r\n")),
             QByteArrayLiteral("a\r\n..\r\nb\r\n"));
}

void TestSmtpClient::leavesOtherFullStopsAlone()
{
    // The other half: over-escaping arrives as visible stray dots in the message.
    QCOMPARE(core::smtp::dotStuff(QByteArrayLiteral("see nestdrive.myddns.me now")),
             QByteArrayLiteral("see nestdrive.myddns.me now"));

    QCOMPARE(core::smtp::dotStuff(QByteArray()), QByteArray());
}

void TestSmtpClient::passesAnAsciiHeaderThrough()
{
    // Encoding when there is no need to produces mojibake in a few older clients.
    QCOMPARE(core::smtp::encodeHeader(QStringLiteral("Your NestDrive link")),
             QByteArrayLiteral("Your NestDrive link"));
}

void TestSmtpClient::encodesANonAsciiHeader()
{
    const QByteArray encoded = core::smtp::encodeHeader(QStringLiteral("Länk — klar"));

    QVERIFY2(encoded.startsWith("=?UTF-8?B?"), encoded.constData());
    QVERIFY2(encoded.endsWith("?="), encoded.constData());

    // Round-trips, which is the property that matters rather than the exact bytes.
    const QByteArray payload =
        encoded.mid(10, encoded.size() - 12);   // between "=?UTF-8?B?" and "?="

    QCOMPARE(QString::fromUtf8(QByteArray::fromBase64(payload)),
             QStringLiteral("Länk — klar"));
}

void TestSmtpClient::encodesANewlineOutOfAHeader()
{
    // Header injection. A subject is one of the few header values built from data
    // that came from outside this file, and a bare newline in one lets whatever
    // follows become a header of its own — Bcc, for instance.
    const QByteArray encoded =
        core::smtp::encodeHeader(QStringLiteral("link\r\nBcc: someone@example.com"));

    QVERIFY2(!encoded.contains('\n'), encoded.constData());
    QVERIFY2(!encoded.contains('\r'), encoded.constData());
    QVERIFY2(encoded.startsWith("=?UTF-8?B?"), encoded.constData());
}

void TestSmtpClient::readsAReplyCode()
{
    QCOMPARE(core::smtp::replyCode(QByteArrayLiteral("250 2.1.0 Ok")), 250);
    QCOMPARE(core::smtp::replyCode(QByteArrayLiteral("535 5.7.8 Bad credentials")), 535);
    QCOMPARE(core::smtp::replyCode(QByteArrayLiteral("354")), 354);

    // Not a reply at all. Returning -1 rather than 0 keeps it out of the success
    // range by construction.
    QCOMPARE(core::smtp::replyCode(QByteArrayLiteral("hello")), -1);
    QCOMPARE(core::smtp::replyCode(QByteArray()), -1);
}

void TestSmtpClient::tellsAContinuationFromAFinalLine()
{
    QVERIFY(!core::smtp::isFinalLine(QByteArrayLiteral("250-SIZE 35882577")));
    QVERIFY(!core::smtp::isFinalLine(QByteArrayLiteral("250-fake.example")));

    QVERIFY(core::smtp::isFinalLine(QByteArrayLiteral("250 AUTH PLAIN LOGIN")));
    QVERIFY(core::smtp::isFinalLine(QByteArrayLiteral("250")));
}

// ── Message ─────────────────────────────────────────────────────────────────

void TestSmtpClient::buildsTheRequiredHeaders()
{
    const QDateTime when(QDate(2026, 12, 5), QTime(13, 45, 0));

    const QByteArray message =
        core::smtp::buildMessage(QStringLiteral("owner@example.com"),
                                 QStringLiteral("owner@example.com"),
                                 QStringLiteral("Your NestDrive link"),
                                 QStringLiteral("http://nestdrive.myddns.me:9090"),
                                 when);

    for (const char* header : { "From: ", "To: ", "Subject: ", "Date: ",
                                "Message-ID: ", "MIME-Version: 1.0",
                                "Content-Type: text/plain; charset=UTF-8" }) {
        QVERIFY2(message.contains(header), header);
    }

    // The date is passed in rather than read from the clock precisely so this can be
    // asserted: a Date header in the wrong format is a reason to be filed as spam.
    QVERIFY2(message.contains("Date: Sat, 05 Dec 2026 13:45:00"),
             message.left(300).constData());
}

void TestSmtpClient::bodySurvivesTheRoundTrip()
{
    // Non-ASCII included, because a body that arrives as question marks is
    // indistinguishable from a bug in the builder.
    const QString body =
        QStringLiteral("Your files are at http://nestdrive.myddns.me:9090 — enjoy.");

    const QByteArray message =
        core::smtp::buildMessage(QStringLiteral("a@example.com"),
                                 QStringLiteral("b@example.com"),
                                 QStringLiteral("subject"), body,
                                 QDateTime::currentDateTime());

    QCOMPARE(decodeBody(QByteArray(message).replace("\r\n", "\n")), body);
}

void TestSmtpClient::wrapsTheEncodedBody()
{
    // Base64 in a mail body is required to be wrapped, and an over-long line is
    // another reason to be rejected or reformatted in transit.
    const QByteArray message =
        core::smtp::buildMessage(QStringLiteral("a@example.com"),
                                 QStringLiteral("b@example.com"),
                                 QStringLiteral("subject"),
                                 QString(5000, QLatin1Char('x')),
                                 QDateTime::currentDateTime());

    for (const QByteArray& line : message.split('\n'))
        QVERIFY2(line.size() <= 78, QByteArray::number(line.size()).constData());
}

// ── Refusals that need no server ────────────────────────────────────────────

void TestSmtpClient::refusesAnUnconfiguredAccount()
{
    // Refused through finished() rather than by returning, so a caller never has to
    // check first and never has to wonder whether a signal is coming.
    core::SmtpClient client;
    QSignalSpy       done(&client, &core::SmtpClient::finished);

    client.send(core::SmtpAccount(), QStringLiteral("someone@example.com"),
                QStringLiteral("subject"), QStringLiteral("body"));

    QCOMPARE(done.count(), 1);
    QCOMPARE(done.first().at(0).toBool(), false);
    QVERIFY(!done.first().at(1).toString().trimmed().isEmpty());
}

void TestSmtpClient::refusesWithNoRecipient()
{
    core::SmtpClient client;
    QSignalSpy       done(&client, &core::SmtpClient::finished);

    client.send(accountFor(25), QStringLiteral("  "), QStringLiteral("subject"),
                QStringLiteral("body"));

    QCOMPARE(done.count(), 1);
    QCOMPARE(done.first().at(0).toBool(), false);
}

// ── The whole conversation ──────────────────────────────────────────────────

void TestSmtpClient::deliversAMessage()
{
    FakeSmtp server;
    QVERIFY(server.listen());

    core::SmtpClient client;
    QSignalSpy       done(&client, &core::SmtpClient::finished);

    client.send(accountFor(server.port()), QStringLiteral("friend@example.com"),
                QStringLiteral("Your NestDrive link"),
                QStringLiteral("http://nestdrive.myddns.me:9090"));

    QVERIFY(done.wait(15'000));
    QCOMPARE(done.count(), 1);
    QVERIFY2(done.first().at(0).toBool(),
             qPrintable(done.first().at(1).toString()));

    // The envelope, in order. Checked as a sequence because the bug this guards
    // against is a step issued out of turn, which each command in isolation would
    // pass.
    const QStringList issued = server.commands();

    QVERIFY2(issued.contains(QStringLiteral("EHLO nestdrive")),
             qPrintable(issued.join(QStringLiteral(" | "))));
    QVERIFY2(issued.contains(QStringLiteral("MAIL FROM:<owner@example.com>")),
             qPrintable(issued.join(QStringLiteral(" | "))));
    QVERIFY2(issued.contains(QStringLiteral("RCPT TO:<friend@example.com>")),
             qPrintable(issued.join(QStringLiteral(" | "))));
    QVERIFY2(issued.contains(QStringLiteral("DATA")),
             qPrintable(issued.join(QStringLiteral(" | "))));

    QVERIFY(issued.indexOf(QStringLiteral("MAIL FROM:<owner@example.com>"))
            < issued.indexOf(QStringLiteral("DATA")));

    // And the message itself arrived intact.
    QCOMPARE(decodeBody(server.received()),
             QStringLiteral("http://nestdrive.myddns.me:9090"));
}

void TestSmtpClient::usesLoginWhenPlainIsNotOffered()
{
    // Both mechanisms are in real use, and a provider that offers only one of them
    // must not be treated as offering none.
    FakeSmtp server;
    server.setOfferPlain(false);
    QVERIFY(server.listen());

    core::SmtpClient client;
    QSignalSpy       done(&client, &core::SmtpClient::finished);

    client.send(accountFor(server.port()), QStringLiteral("friend@example.com"),
                QStringLiteral("subject"), QStringLiteral("body"));

    QVERIFY(done.wait(15'000));
    QVERIFY2(done.first().at(0).toBool(),
             qPrintable(done.first().at(1).toString()));

    QVERIFY2(server.commands().contains(QStringLiteral("AUTH LOGIN")),
             qPrintable(server.commands().join(QStringLiteral(" | "))));
}

void TestSmtpClient::reportsTheServersRefusalVerbatim()
{
    // The single most likely failure in practice: a Gmail account with no app
    // password. The provider's own sentence names the real problem, and paraphrasing
    // it would throw away the only part worth reading.
    FakeSmtp server;
    server.setAuthReply(QByteArrayLiteral(
        "535 5.7.8 Username and Password not accepted. For more information, go to "
        "https://support.google.com/mail/?p=BadCredentials"));
    QVERIFY(server.listen());

    core::SmtpClient client;
    QSignalSpy       done(&client, &core::SmtpClient::finished);

    client.send(accountFor(server.port()), QStringLiteral("friend@example.com"),
                QStringLiteral("subject"), QStringLiteral("body"));

    QVERIFY(done.wait(15'000));
    QCOMPARE(done.count(), 1);
    QCOMPARE(done.first().at(0).toBool(), false);

    const QString detail = done.first().at(1).toString();

    QVERIFY2(detail.contains(QStringLiteral("535")), qPrintable(detail));
    QVERIFY2(detail.contains(QStringLiteral("BadCredentials")), qPrintable(detail));
}

void TestSmtpClient::dotStuffingSurvivesTheWire()
{
    // The payoff for dotStuff(), end to end: a body containing the one line that
    // would otherwise terminate the message early, checked after a real server has
    // un-stuffed it. Unit-testing the function alone would not catch the stuffing
    // being applied in the wrong place, or twice.
    const QString body = QStringLiteral("before\r\n.\r\nafter\r\n.hidden");

    FakeSmtp server;
    QVERIFY(server.listen());

    core::SmtpClient client;
    QSignalSpy       done(&client, &core::SmtpClient::finished);

    client.send(accountFor(server.port()), QStringLiteral("friend@example.com"),
                QStringLiteral("subject"), body);

    QVERIFY(done.wait(15'000));
    QVERIFY2(done.first().at(0).toBool(),
             qPrintable(done.first().at(1).toString()));

    // Base64 in transit, so the dots were never on the wire as dots — which is the
    // belt to dotStuff()'s braces, and worth stating: the encoding is what makes this
    // safe today, and dotStuff() is what keeps it safe if the encoding ever changes.
    QCOMPARE(decodeBody(server.received()), body);
}

QTEST_MAIN(TestSmtpClient)
#include "tst_smtpclient.moc"
