#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QObject>
#include <QString>

#include <memory>

class QSslSocket;
class QTimer;

namespace core {

namespace smtp {

/**
 * @brief How the connection is encrypted.
 *
 * Both of the first two are in real use and neither is obsolete, which is why this
 * is a setting rather than a guess: port 587 with STARTTLS is what most providers
 * document today, and port 465 with TLS from the first byte is what plenty of them
 * still run alongside it.
 */
enum class Security
{
    StartTls,      ///< Connect in the clear, then upgrade. Port 587.
    ImplicitTls,   ///< TLS before the greeting. Port 465.
    None,          ///< No encryption. For a mail relay on the same machine only.
};

QString  securityToString(Security security);
Security securityFromString(const QString& text);

/**
 * @brief Doubles a leading full stop on every line.
 *
 * RFC 5321 §4.5.2. A line consisting of a single "." ends the message, so any line
 * in the body that begins with one has to be escaped or the message is truncated
 * there and the rest is interpreted as SMTP commands.
 *
 * Pure and tested, because the failure is both silent and rare: it needs a body
 * whose line happens to start with a full stop, which no casual test produces and
 * which a real message eventually will.
 */
QByteArray dotStuff(const QByteArray& body);

/**
 * @brief Encodes a header value when it is not plain ASCII.
 *
 * RFC 2047 encoded-word. Returned unchanged when every character is printable ASCII,
 * both because that is the common case and because an unnecessary encoded-word shows
 * up as mojibake in a few older clients.
 */
QByteArray encodeHeader(const QString& text);

/**
 * @brief The numeric reply code, or -1 when the line does not carry one.
 */
int replyCode(const QByteArray& line);

/**
 * @brief Whether this line completes a reply.
 *
 * SMTP continues a multi-line reply by writing a hyphen after the code — `250-SIZE`
 * then `250 HELP` — and acting on the first line of a capability list instead of the
 * last is a way to send the next command while the server is still talking.
 */
bool isFinalLine(const QByteArray& line);

/**
 * @brief Builds the RFC 5322 message handed to DATA.
 *
 * Separate from sending so it can be tested without a server, and so the awkward
 * parts — UTF-8 in a subject, a date in the one format the specification allows,
 * a Message-ID — are checked rather than hoped for.
 *
 * @param when Passed in rather than read from the clock, so a test can assert on
 *        the Date header instead of merely observing that one is present.
 */
QByteArray buildMessage(const QString&   from,
                        const QString&   to,
                        const QString&   subject,
                        const QString&   body,
                        const QDateTime& when);

} // namespace smtp

/**
 * @brief The mailbox to send through.
 *
 * The owner's own, deliberately. There is no free service a desktop application can
 * send through on somebody's behalf: an API key compiled into a published binary is
 * extracted on the first afternoon and then spends somebody else's quota sending
 * somebody else's mail. So this asks for credentials the owner already has, which
 * also means nothing is shared with a third party that was not already handling
 * their email.
 */
struct SmtpAccount
{
    QString        host;
    quint16        port     = 587;
    smtp::Security security = smtp::Security::StartTls;

    QString username;
    QString password;

    /**
     * The address the mail claims to be from.
     *
     * Usually the same as the username and not always: providers that allow aliases
     * will refuse a From that the authenticated account is not permitted to use,
     * with a rejection that mentions neither field by name.
     */
    QString fromAddress;

    bool isConfigured() const
    {
        return !host.trimmed().isEmpty() && !fromAddress.trimmed().isEmpty();
    }
};

/**
 * @class SmtpClient
 * @brief Sends one message, asynchronously.
 *
 * ### Why this exists at all
 *
 * Qt has no SMTP client, and QNetworkAccessManager does not speak it. The options
 * were a dependency, shelling out to `curl`, or this. `curl` was rejected because the
 * password would have to reach it somehow, and every route to that — argv, an
 * environment variable, a temporary file — is readable by other processes on the same
 * machine for as long as the call lasts.
 *
 * SMTP is a line protocol with about eight steps, so the whole of it is below and the
 * fiddly parts are pure functions in the `smtp` namespace above, tested on their own.
 *
 * ### One message at a time
 *
 * send() while a message is in flight is refused rather than queued. This sends on
 * the order of one mail a week — when the link changes — and a queue would be more
 * machinery than the thing it serves.
 *
 * ### finished() is emitted exactly once per send()
 *
 * The same guarantee ConnectionCheck and ListenerProbe make, and for the same
 * reason: a second emission re-runs whatever the caller does with the result, and in
 * this application that means writing to the config file and updating the window.
 */
class SmtpClient : public QObject
{
    Q_OBJECT

public:
    /// Long enough for a slow provider, short enough not to look like a hang.
    static constexpr int TimeoutMs = 30'000;

    explicit SmtpClient(QObject* parent = nullptr);
    ~SmtpClient() override;

    /** True between send() and finished(). */
    bool isBusy() const { return m_busy; }

    /**
     * @brief Sends one message.
     *
     * Does nothing but emit finished(false, …) if the account is not configured or a
     * message is already in flight, so a caller never has to check first.
     */
    void send(const SmtpAccount& account,
              const QString&     recipient,
              const QString&     subject,
              const QString&     body);

signals:
    /**
     * @param detail On failure, the server's own words wherever there are any. A
     *        provider's rejection names the real problem — an app password that was
     *        never created, a From the account may not use — and paraphrasing it
     *        loses exactly the part worth reading.
     */
    void finished(bool ok, const QString& detail);

private:
    /// Where the conversation has got to. One step per server reply.
    enum class Stage
    {
        Greeting,
        Ehlo,
        StartTls,
        EhloAfterTls,
        AuthPlain,
        AuthLoginUser,
        AuthLoginPassword,
        MailFrom,
        RcptTo,
        Data,
        Payload,
        Quit,
    };

    void writeLine(const QByteArray& line);
    void advance(const QByteArray& reply);
    void beginAuthentication();
    void conclude(bool ok, const QString& detail);
    void onReadyRead();

    SmtpAccount m_account;
    QString     m_recipient;
    QByteArray  m_message;

    std::unique_ptr<QSslSocket> m_socket;
    std::unique_ptr<QTimer>     m_timeout;

    Stage      m_stage = Stage::Greeting;
    QByteArray m_buffer;         ///< Partial line carried between readyRead calls.
    QByteArray m_capabilities;   ///< The EHLO reply, for choosing an AUTH mechanism.

    bool m_busy = false;
};

} // namespace core
