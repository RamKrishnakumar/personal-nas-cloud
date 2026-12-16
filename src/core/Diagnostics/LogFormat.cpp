#include "core/Diagnostics/LogFormat.h"

#include <QDateTime>
#include <QRegularExpression>

namespace core {

QString logLevelTag(QtMsgType type)
{
    // Padded to five characters so the message column starts at the same offset on
    // every line. A ragged left edge is the difference between a log that can be
    // skimmed for the one WARN among four hundred lines and one that cannot.
    switch (type) {
    case QtDebugMsg:    return QStringLiteral("DEBUG");
    case QtInfoMsg:     return QStringLiteral("INFO ");
    case QtWarningMsg:  return QStringLiteral("WARN ");
    case QtCriticalMsg: return QStringLiteral("ERROR");
    case QtFatalMsg:    return QStringLiteral("FATAL");
    }

    return QStringLiteral("INFO ");
}

bool shouldRecord(QtMsgType type, LogDetail detail)
{
    if (type == QtDebugMsg)
        return detail == LogDetail::Verbose;

    return true;
}

QString redactSecrets(QString text)
{
    // Built once. These are called on every recorded line, and QRegularExpression
    // compiles its pattern on first use — constructing five of them per message would
    // make logging the most expensive thing in the process.
    //
    // Each pattern keeps the name and discards the value, and each is anchored on
    // something that only appears in the shape it describes.

    // password=…, token: …, api_key=… — the key=value shape, in query strings,
    // configuration dumps and anything built with QUrlQuery.
    static const QRegularExpression keyValue(
        QStringLiteral(R"(\b(password|passwd|pwd|token|secret|api[_-]?key)(\s*[=:]\s*))"
                       R"(([^\s&;,"']+))"),
        QRegularExpression::CaseInsensitiveOption);

    // HTTP's two credential schemes. Matched on the scheme word rather than on the
    // header name, so an Authorization header logged without its name is still caught.
    static const QRegularExpression httpAuth(
        QStringLiteral(R"(\b(Basic|Bearer)\s+([A-Za-z0-9+/=._~-]{8,}))"),
        QRegularExpression::CaseInsensitiveOption);

    // SMTP's, which is base64 of a NUL-separated triple and therefore contains the
    // mail password in full. See core::smtp::SmtpClient.
    static const QRegularExpression smtpAuth(
        QStringLiteral(R"(\b(AUTH\s+(?:PLAIN|LOGIN))\s+(\S+))"),
        QRegularExpression::CaseInsensitiveOption);

    // Session cookies are credentials for as long as they are valid, so a log holding
    // one is a log that can be replayed. To end of line only: a message may carry
    // several headers and swallowing the rest would hide more than it protects.
    static const QRegularExpression cookie(
        QStringLiteral(R"(\b(Set-Cookie|Cookie)(\s*:\s*)([^\r\n]+))"),
        QRegularExpression::CaseInsensitiveOption);

    // scheme://user:password@host, which is how a password reaches a log without
    // anybody deciding to put it there — QNetworkReply::errorString() quotes the URL.
    static const QRegularExpression urlUserInfo(
        QStringLiteral(R"((//[^/\s:@]+):([^/\s@]+)@)"));

    const QString redacted = QStringLiteral("[redacted]");

    text.replace(keyValue,    QStringLiteral("\\1\\2") + redacted);
    text.replace(httpAuth,    QStringLiteral("\\1 ") + redacted);
    text.replace(smtpAuth,    QStringLiteral("\\1 ") + redacted);
    text.replace(cookie,      QStringLiteral("\\1\\2") + redacted);
    text.replace(urlUserInfo, QStringLiteral("\\1:") + redacted + QStringLiteral("@"));

    return text;
}

QString formatLogLine(QtMsgType        type,
                      const QString&   message,
                      const QDateTime& when,
                      const QString&   location)
{
    // Milliseconds included deliberately. The question this log gets asked most often
    // is "what happened immediately before the crash", and at second resolution the
    // last four lines of a startup sequence share a timestamp and lose their order.
    //
    // Local time rather than UTC, because every other clock the owner will compare it
    // against — the Windows event log, Console.app, the timestamp on a screenshot —
    // is local, and a silent six-hour offset has cost an evening before.
    QString line = QStringLiteral("%1 %2 %3")
                       .arg(when.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")),
                            logLevelTag(type),
                            redactSecrets(message).trimmed());

    if (!location.isEmpty())
        line += QStringLiteral("  (%1)").arg(location);

    // Newlines inside a message would break the one-record-per-line property every
    // reader of this file depends on, including tail() and any future grep. Folded
    // rather than dropped: the text still reads, and the arrow says it was folded.
    line.replace(QLatin1Char('\r'), QString());
    line.replace(QLatin1Char('\n'), QStringLiteral(" ↵ "));

    return line;
}

bool needsRotation(qint64 currentBytes, qint64 pendingBytes, qint64 maxBytes)
{
    if (maxBytes <= 0 || currentBytes <= 0)
        return false;

    return currentBytes + pendingBytes > maxBytes;
}

} // namespace core
