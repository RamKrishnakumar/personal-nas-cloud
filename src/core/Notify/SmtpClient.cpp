#include "core/Notify/SmtpClient.h"

#include <QCoreApplication>
#include <QDebug>
#include <QRandomGenerator>
#include <QSslSocket>
#include <QTimer>

namespace core {
namespace smtp {

QString securityToString(Security security)
{
    switch (security) {
    case Security::ImplicitTls:
        return QStringLiteral("tls");
    case Security::None:
        return QStringLiteral("none");
    case Security::StartTls:
        break;
    }

    return QStringLiteral("starttls");
}

Security securityFromString(const QString& text)
{
    const QString value = text.trimmed().toLower();

    if (value == QLatin1String("tls") || value == QLatin1String("ssl")
        || value == QLatin1String("implicit")) {
        return Security::ImplicitTls;
    }

    if (value == QLatin1String("none") || value == QLatin1String("plain"))
        return Security::None;

    // STARTTLS is the default for anything unrecognised, deliberately. Of the three
    // it is both the most widely documented and the one that fails loudly rather than
    // silently if it is the wrong guess.
    return Security::StartTls;
}

QByteArray dotStuff(const QByteArray& body)
{
    QByteArray out;
    out.reserve(body.size() + 16);

    bool atLineStart = true;

    for (const char c : body) {
        if (atLineStart && c == '.')
            out += '.';

        out += c;
        atLineStart = (c == '\n');
    }

    return out;
}

QByteArray encodeHeader(const QString& text)
{
    const QByteArray utf8 = text.toUtf8();

    bool plain = true;
    for (const char c : utf8) {
        // Control characters are excluded as well as non-ASCII: a newline in a header
        // value is header injection, and a subject is one of the few header values
        // that comes from outside this file.
        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E) {
            plain = false;
            break;
        }
    }

    if (plain)
        return utf8;

    return QByteArrayLiteral("=?UTF-8?B?") + utf8.toBase64() + QByteArrayLiteral("?=");
}

int replyCode(const QByteArray& line)
{
    if (line.size() < 3)
        return -1;

    bool ok   = false;
    const int code = line.left(3).toInt(&ok);

    return ok ? code : -1;
}

bool isFinalLine(const QByteArray& line)
{
    // Exactly three digits and then anything but a hyphen. A bare "250" with nothing
    // after it is final too, which is why the length case answers true.
    if (line.size() < 4)
        return true;

    return line.at(3) != '-';
}

QByteArray buildMessage(const QString&   from,
                        const QString&   to,
                        const QString&   subject,
                        const QString&   body,
                        const QDateTime& when)
{
    // RFC 5322 §3.3 wants the offset as +hhmm, which is what the 't' specifier gives.
    // Qt's Qt::RFC2822Date would also do, and is avoided because it renders a UTC
    // offset as "+0000" only for a QDateTime that knows its offset — and one built
    // from a local clock in a test does not.
    const QString date = when.toString(QStringLiteral("ddd, dd MMM yyyy HH:mm:ss t"));

    // Enough entropy that two machines sending in the same second do not collide, and
    // the host part is deliberately generic: a real hostname here leaks the machine
    // name to every recipient.
    const QString messageId =
        QStringLiteral("<%1.%2@nestdrive.invalid>")
            .arg(when.toSecsSinceEpoch())
            .arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'));

    QByteArray message;
    message += "From: " + encodeHeader(from) + "\r\n";
    message += "To: " + encodeHeader(to) + "\r\n";
    message += "Subject: " + encodeHeader(subject) + "\r\n";
    message += "Date: " + date.toUtf8() + "\r\n";
    message += "Message-ID: " + messageId.toUtf8() + "\r\n";
    message += "MIME-Version: 1.0\r\n";
    message += "Content-Type: text/plain; charset=UTF-8\r\n";

    // base64 rather than 8bit, because 8BITMIME is advertised by most servers and
    // required by none, and a body that arrives as question marks is indistinguishable
    // from a bug in this file.
    message += "Content-Transfer-Encoding: base64\r\n";
    message += "\r\n";

    // Wrapped at 76 columns, which base64 in a mail body is required to be.
    const QByteArray encoded = body.toUtf8().toBase64();
    for (qsizetype i = 0; i < encoded.size(); i += 76)
        message += encoded.mid(i, 76) + "\r\n";

    return message;
}

} // namespace smtp

// ── Client ──────────────────────────────────────────────────────────────────

SmtpClient::SmtpClient(QObject* parent)
    : QObject(parent)
    , m_timeout(std::make_unique<QTimer>())
{
    m_timeout->setSingleShot(true);

    connect(m_timeout.get(), &QTimer::timeout, this, [this] {
        conclude(false, tr("The mail server did not answer within %1 seconds.")
                            .arg(TimeoutMs / 1000));
    });
}

SmtpClient::~SmtpClient() = default;

void SmtpClient::send(const SmtpAccount& account,
                      const QString&     recipient,
                      const QString&     subject,
                      const QString&     body)
{
    if (m_busy) {
        // Not queued. See the class note: this sends about one message a week.
        emit finished(false, tr("A message is already being sent."));
        return;
    }

    if (!account.isConfigured()) {
        emit finished(false, tr("The mail server and the From address both have to "
                                "be filled in before anything can be sent."));
        return;
    }

    if (recipient.trimmed().isEmpty()) {
        emit finished(false, tr("There is no address to send to."));
        return;
    }

    m_account   = account;
    m_recipient = recipient.trimmed();
    m_message   = smtp::buildMessage(account.fromAddress, m_recipient, subject, body,
                                     QDateTime::currentDateTime());

    m_busy         = true;
    m_stage        = Stage::Greeting;
    m_buffer.clear();
    m_capabilities.clear();

    m_socket = std::make_unique<QSslSocket>();

    connect(m_socket.get(), &QSslSocket::readyRead, this, &SmtpClient::onReadyRead);

    connect(m_socket.get(), &QSslSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError) {
        conclude(false, m_socket ? m_socket->errorString()
                                 : tr("The connection failed."));
    });

    // Reported separately from errorOccurred, because a certificate problem has a
    // completely different remedy from a refused connection and the generic socket
    // error for it says only "SSL handshake failed".
    connect(m_socket.get(), &QSslSocket::sslErrors, this,
            [this](const QList<QSslError>& errors) {
        QStringList reasons;
        for (const QSslError& error : errors)
            reasons << error.errorString();

        conclude(false, tr("The mail server's certificate was not accepted: %1")
                            .arg(reasons.join(QStringLiteral("; "))));
    });

    m_timeout->start(TimeoutMs);

    qInfo().noquote() << "[Mail] Connecting to" << m_account.host << "port"
                      << m_account.port
                      << "|" << smtp::securityToString(m_account.security);

    if (m_account.security == smtp::Security::ImplicitTls)
        m_socket->connectToHostEncrypted(m_account.host, m_account.port);
    else
        m_socket->connectToHost(m_account.host, m_account.port);
}

void SmtpClient::writeLine(const QByteArray& line)
{
    if (!m_socket)
        return;

    m_socket->write(line + "\r\n");
    m_socket->flush();
}

void SmtpClient::onReadyRead()
{
    if (!m_socket)
        return;

    m_buffer += m_socket->readAll();

    // Line at a time, and only acting on the line that completes a reply. A
    // capability list arrives as several lines in one read, and answering the first
    // of them would put a command on the wire mid-sentence.
    while (true) {
        const qsizetype end = m_buffer.indexOf('\n');
        if (end < 0)
            return;

        QByteArray line = m_buffer.left(end);
        m_buffer.remove(0, end + 1);

        if (line.endsWith('\r'))
            line.chop(1);

        if (!m_busy)
            return;

        if (!smtp::isFinalLine(line)) {
            m_capabilities += line + "\n";
            continue;
        }

        m_capabilities += line + "\n";
        advance(line);

        if (!m_busy)
            return;
    }
}

void SmtpClient::beginAuthentication()
{
    if (m_account.username.isEmpty()) {
        // A relay on the same machine, or one that authenticates by address. Skipping
        // straight to the envelope is correct and not a fallback.
        m_stage = Stage::MailFrom;
        writeLine("MAIL FROM:<" + m_account.fromAddress.toUtf8() + ">");
        return;
    }

    const QByteArray offered = m_capabilities.toUpper();

    if (offered.contains("PLAIN")) {
        // RFC 4616: authorisation identity, authentication identity and password,
        // each separated by a NUL. The empty first field means "the same as the
        // authentication identity", which is what every ordinary mailbox wants.
        QByteArray credentials;
        credentials += '\0';
        credentials += m_account.username.toUtf8();
        credentials += '\0';
        credentials += m_account.password.toUtf8();

        m_stage = Stage::AuthPlain;
        writeLine("AUTH PLAIN " + credentials.toBase64());
        return;
    }

    if (offered.contains("LOGIN")) {
        m_stage = Stage::AuthLoginUser;
        writeLine("AUTH LOGIN");
        return;
    }

    // Said plainly, because the usual cause is one setting away: a provider that
    // offers no password mechanism on an unencrypted connection will offer PLAIN the
    // moment STARTTLS is used.
    conclude(false, tr("The mail server offers no password mechanism this can use. "
                       "If the connection is unencrypted, switching it to STARTTLS "
                       "usually resolves it."));
}

void SmtpClient::advance(const QByteArray& reply)
{
    const int code = smtp::replyCode(reply);

    // 2xx is success and 3xx means "go on", which is what DATA and the AUTH exchanges
    // answer. Anything else is the server refusing, and its own sentence is the most
    // useful thing available.
    const bool ok = code >= 200 && code < 400;

    if (!ok) {
        conclude(false, tr("The mail server refused: %1")
                            .arg(QString::fromUtf8(reply).trimmed()));
        return;
    }

    switch (m_stage) {
    case Stage::Greeting:
        m_capabilities.clear();
        m_stage = Stage::Ehlo;
        writeLine("EHLO nestdrive");
        break;

    case Stage::Ehlo:
        if (m_account.security == smtp::Security::StartTls) {
            if (!m_capabilities.toUpper().contains("STARTTLS")) {
                conclude(false, tr("The mail server does not offer STARTTLS on this "
                                   "port. Port 465 with TLS, or port 587, is usually "
                                   "the one wanted."));
                return;
            }

            m_stage = Stage::StartTls;
            writeLine("STARTTLS");
            break;
        }

        beginAuthentication();
        break;

    case Stage::StartTls:
        // The greeting is re-sent after the upgrade because the capability list is
        // allowed to differ once encrypted — and on most providers it does: that is
        // where the password mechanisms appear.
        m_capabilities.clear();
        m_stage = Stage::EhloAfterTls;
        m_socket->startClientEncryption();
        writeLine("EHLO nestdrive");
        break;

    case Stage::EhloAfterTls:
        beginAuthentication();
        break;

    case Stage::AuthPlain:
        m_stage = Stage::MailFrom;
        writeLine("MAIL FROM:<" + m_account.fromAddress.toUtf8() + ">");
        break;

    case Stage::AuthLoginUser:
        m_stage = Stage::AuthLoginPassword;
        writeLine(m_account.username.toUtf8().toBase64());
        break;

    case Stage::AuthLoginPassword:
        // Sent as its own step, and the reply to it is the one that says whether the
        // password was right. A 535 here is what an account without an app password
        // produces, which is why the server's wording is passed through verbatim.
        m_stage = Stage::MailFrom;
        writeLine(m_account.password.toUtf8().toBase64());
        break;

    case Stage::MailFrom:
        m_stage = Stage::RcptTo;
        writeLine("RCPT TO:<" + m_recipient.toUtf8() + ">");
        break;

    case Stage::RcptTo:
        m_stage = Stage::Data;
        writeLine("DATA");
        break;

    case Stage::Data:
        m_stage = Stage::Payload;

        // Dot-stuffed, then terminated by the lone full stop the protocol requires.
        m_socket->write(smtp::dotStuff(m_message));
        m_socket->write("\r\n.\r\n");
        m_socket->flush();
        break;

    case Stage::Payload:
        m_stage = Stage::Quit;
        writeLine("QUIT");

        // Concluded here rather than on the reply to QUIT. Plenty of servers close
        // the connection without answering it, which would otherwise arrive as a
        // socket error after a message that was in fact delivered.
        conclude(true, tr("Sent to %1.").arg(m_recipient));
        break;

    case Stage::Quit:
        break;
    }
}

void SmtpClient::conclude(bool ok, const QString& detail)
{
    if (!m_busy)
        return;

    m_busy = false;
    m_timeout->stop();

    // Detached and handed to the event loop, never destroyed here. This function is
    // reached from the socket's own readyRead, errorOccurred and sslErrors handlers,
    // and deleting a socket inside one of its own handlers tears down the notifier
    // the event dispatcher is part-way through activating. That is an access
    // violation inside QObject::doActivate() with nothing of ours on the stack — see
    // the note in Upnp.cpp, where exactly this cost a day to find.
    if (auto* socket = m_socket.release()) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }

    if (ok)
        qInfo().noquote() << "[Mail] ✅" << detail;
    else
        qWarning().noquote() << "[Mail] ⚠️" << detail;

    emit finished(ok, detail);
}

} // namespace core
