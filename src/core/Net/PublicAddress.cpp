#include "core/Net/PublicAddress.h"

#include "core/Net/ConnectionCheck.h"

#include <QHostAddress>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace core {

QString parsePublicAddress(const QByteArray& body)
{
    const QString text = QString::fromUtf8(body).trimmed();

    // One token. A captive portal's login page, a proxy's error document and an
    // advertisement all contain whitespace long before they contain anything else,
    // so this rejects the realistic failures before parsing even begins.
    if (text.isEmpty() || text.contains(QLatin1Char(' '))
        || text.contains(QLatin1Char('<')) || text.contains(QLatin1Char('\n'))) {
        return {};
    }

    // Parsed rather than pattern-matched, so "999.1.1.1" and "1.2.3" are rejected for
    // the right reason. QHostAddress accepts both families, which is deliberate: a
    // service reached over IPv6 answers with an IPv6 address, and refusing it would
    // make the watcher silently useless on a connection that has one.
    const QHostAddress parsed(text);
    if (parsed.isNull())
        return {};

    // QHostAddress accepts the legacy short forms that inet_aton does, so "1.2.3"
    // parses happily as 1.2.0.3 and "16909060" as 1.2.3.4. A service answering with
    // either is answering with nonsense, and accepting it would publish an address
    // nobody is at. Requiring the text to survive a round trip rejects them without
    // having to enumerate the forms.
    //
    // IPv4 only: IPv6 has several legitimate spellings of the same address — case,
    // zero-run compression, the ::ffff: mapped form — and demanding an exact round
    // trip there would reject valid answers.
    if (parsed.protocol() == QAbstractSocket::IPv4Protocol
        && parsed.toString() != text) {
        return {};
    }

    // Not a usable public address, whatever the service claims. A loopback or
    // link-local answer means the request never left the machine — a proxy, or a
    // resolver pointing the service name somewhere local.
    if (parsed.isLoopback() || parsed.isLinkLocal())
        return {};

    return parsed.toString();
}

QString directAddressUrl(const QString& address, quint16 port)
{
    const QString trimmed = address.trimmed();
    if (trimmed.isEmpty())
        return {};

    // Bracketed when it is IPv6, because http://2001:db8::1:9090 has no way to say
    // where the address stops and the port starts. RFC 3986 §3.2.2.
    const QHostAddress parsed(trimmed);
    const QString host = parsed.protocol() == QAbstractSocket::IPv6Protocol
                             ? QStringLiteral("[%1]").arg(trimmed)
                             : trimmed;

    return QStringLiteral("http://%1:%2").arg(host, QString::number(port));
}

PublicAddressWatcher::PublicAddressWatcher(QObject* parent)
    : QObject(parent)
{
    connect(&m_timer, &QTimer::timeout, this, &PublicAddressWatcher::checkNow);
}

void PublicAddressWatcher::setServiceUrl(const QString& url)
{
    m_serviceUrl = url.trimmed();
}

void PublicAddressWatcher::start(int intervalMs)
{
    m_timer.start(intervalMs);

    // Immediately, rather than waiting out the first interval. Five minutes of a
    // window showing no address at all, on a machine where there is one, reads as a
    // fault.
    checkNow();
}

void PublicAddressWatcher::stop()
{
    m_timer.stop();
}

void PublicAddressWatcher::checkNow()
{
    if (m_inFlight)
        return;

    const QString service =
        m_serviceUrl.isEmpty() ? QString::fromLatin1(PublicAddressService) : m_serviceUrl;

    // Two lines. `QNetworkRequest request(QUrl(service))` declares a function — the
    // most vexing parse, which this project has now been caught by three times.
    const QUrl url(service);
    QNetworkRequest request(url);

    m_inFlight  = true;
    auto* reply = m_net.get(request);

    // Qt has no per-request timeout that covers a server which accepts and then says
    // nothing, so the abort is explicit. Parented to the reply, so it goes when the
    // reply does.
    auto* timeout = new QTimer(reply);
    timeout->setSingleShot(true);
    connect(timeout, &QTimer::timeout, reply, &QNetworkReply::abort);
    timeout->start(TimeoutMs);

    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        m_inFlight = false;
        reply->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            emit lookupFailed(reply->errorString());
            return;
        }

        const QString found = parsePublicAddress(reply->readAll());

        if (found.isEmpty()) {
            emit lookupFailed(
                tr("The address service answered with something that is not an "
                   "address."));
            return;
        }

        // Kept before the signals, so a handler asking address() during one gets the
        // new value rather than the old.
        const QString previous = m_address;
        m_address              = found;

        emit addressConfirmed(found);

        if (found != previous)
            emit addressChanged(found, previous);
    });
}

} // namespace core
