#include "core/Net/ExternalReach.h"

#include <QDebug>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace core {

// A generic fetcher rather than a port scanner, because what needs establishing is
// that an ordinary HTTP request from an ordinary place arrives — which is the thing
// a visitor will do, and not quite the same claim as "the port is open".
const char* const ExternalReachCheck::DefaultServiceTemplate =
    "https://api.codetabs.com/v1/proxy?quest=%1";

namespace {

/**
 * Words these services use for a connection that was actively refused.
 *
 * Matched on substrings because the wording belongs to whichever service is
 * configured and to whatever HTTP library it is built on. The codes are the stable
 * part: ECONNREFUSED is the same string in every runtime that reports one.
 */
const char* const RefusedMarkers[] = {
    "econnrefused", "connection refused", "refused to connect", "actively refused",
};

/// And for a connection that went unanswered.
const char* const TimeoutMarkers[] = {
    "etimedout", "timed out", "timeout", "esockettimedout", "connect_timeout",
};

/// Names that do not resolve. Reported separately from a dead port.
const char* const DnsMarkers[] = {
    "enotfound", "eai_again", "getaddrinfo", "could not resolve", "name not resolved",
    "nxdomain", "dns",
};

bool mentionsAny(const QString& haystack, const char* const markers[], int count)
{
    for (int i = 0; i < count; ++i) {
        if (haystack.contains(QLatin1String(markers[i]), Qt::CaseInsensitive))
            return true;
    }

    return false;
}

template <int N>
bool mentionsAny(const QString& haystack, const char* const (&markers)[N])
{
    return mentionsAny(haystack, markers, N);
}

} // namespace

QString reachVerdictName(ReachVerdict verdict)
{
    switch (verdict) {
    case ReachVerdict::Open:          return QStringLiteral("Open");
    case ReachVerdict::Refused:       return QStringLiteral("Refused");
    case ReachVerdict::Filtered:      return QStringLiteral("Filtered");
    case ReachVerdict::NoAddress:     return QStringLiteral("NoAddress");
    case ReachVerdict::ServiceFailed: return QStringLiteral("ServiceFailed");
    case ReachVerdict::Unchecked:     break;
    }

    return QStringLiteral("Unchecked");
}

ReachResult interpretExternalReach(int            serviceStatus,
                                   const QString& serviceError,
                                   const QString& body,
                                   const QString& target)
{
    ReachResult result;

    // ── Could the service be used at all? ────────────────────────────────────
    // First, and kept entirely separate from the network verdicts. This branch says
    // nothing about the owner's router, and the tempting mistake — folding it into
    // Filtered, since both amount to "no answer" — would send somebody to
    // reconfigure a working router because a free service was down.
    if (serviceStatus == 0 && !serviceError.trimmed().isEmpty()) {
        result.verdict  = ReachVerdict::ServiceFailed;
        result.headline = QObject::tr("The checking service could not be reached");
        result.detail   = QObject::tr(
            "This says nothing about your own setup: the request never left for %1. "
            "Reported: %2")
            .arg(target, serviceError.trimmed());
        result.nextStep = QObject::tr("Try again in a moment, or choose a different "
                                      "checking service in Settings.");
        return result;
    }

    const QString evidence = serviceError.trimmed().isEmpty()
                                 ? body
                                 : serviceError + QLatin1Char(' ') + body;

    // ── Refused, before timed out ────────────────────────────────────────────
    // Ordered deliberately. A service that refuses a connection and then gives up
    // can mention both, and of the two "refused" is the stronger evidence: it took a
    // real reset from a real device to produce it.
    if (mentionsAny(evidence, RefusedMarkers)) {
        result.verdict  = ReachVerdict::Refused;
        result.headline = QObject::tr("Reached your connection, but nothing is "
                                      "forwarded");
        result.detail   = QObject::tr(
            "A device at %1 answered the attempt and refused it. That is worth "
            "knowing precisely: packets do reach you, so your provider is not "
            "blocking the port and you are not behind their shared NAT. Your router "
            "simply has no rule sending this port onwards.")
            .arg(target);
        result.nextStep = QObject::tr(
            "Check the port forwarding on your router. The likeliest cause is a "
            "second, older rule using the same external port — routers match the "
            "first and ignore the rest — or a rule attached to the wrong internet "
            "connection. See the user guide, section 4.2.");
        return result;
    }

    if (mentionsAny(evidence, DnsMarkers) && !mentionsAny(evidence, TimeoutMarkers)) {
        result.verdict  = ReachVerdict::Filtered;
        result.headline = QObject::tr("That name could not be looked up");
        result.detail   = QObject::tr(
            "Nothing on the internet can find %1, so nothing reaches this computer "
            "whatever the router is doing.")
            .arg(target);
        result.nextStep = QObject::tr(
            "Check the hostname in Settings, and that it is set up as a DNS Host (A) "
            "record rather than a redirect. See the user guide, section 4.3.");
        return result;
    }

    if (mentionsAny(evidence, TimeoutMarkers)) {
        result.verdict  = ReachVerdict::Filtered;
        result.headline = QObject::tr("Nothing answered from outside");
        result.detail   = QObject::tr(
            "The attempt to reach %1 went unanswered rather than being refused, "
            "which means the packets were discarded without a reply. A provider "
            "filtering the port and a firewall set to drop both look like this.")
            .arg(target);
        result.nextStep = QObject::tr(
            "Check that this computer's firewall allows incoming connections on this "
            "port, and that your connection is not behind your provider's shared "
            "NAT — NestDrive reports that on the Remote access window.");
        return result;
    }

    // ── Anything the service answered successfully ───────────────────────────
    // A 2xx from the service means it completed a fetch, and since the markers above
    // did not match there is no failure described in the body either. That is a
    // request that travelled from the internet to this server and came back.
    //
    // The status our *own* server returned is not checked, on purpose: 401 from the
    // sign-in gate is the expected answer and is just as much proof of reachability
    // as 200 would be. Requiring 200 would report a correctly protected server as
    // unreachable.
    if (serviceStatus >= 200 && serviceStatus < 300) {
        result.verdict  = ReachVerdict::Open;
        result.headline = QObject::tr("Reachable from the internet");
        result.detail   = QObject::tr(
            "A request from outside your network reached %1 and was answered. The "
            "link works for anyone, not only on your own network.")
            .arg(target);
        return result;
    }

    // The service answered, but not with success and not with anything recognisable.
    // Reported as the service's problem rather than guessed at: inventing a network
    // verdict from an unparsed response is how a wrong diagnosis gets believed.
    result.verdict  = ReachVerdict::ServiceFailed;
    result.headline = QObject::tr("The check did not produce a clear answer");
    result.detail   = QObject::tr(
        "The checking service replied with status %1, which does not say whether %2 "
        "was reached. %3")
        .arg(QString::number(serviceStatus), target, body.left(200));
    result.nextStep = QObject::tr("Try again, or choose a different checking service "
                                  "in Settings.");
    return result;
}

// ── The check ───────────────────────────────────────────────────────────────

ExternalReachCheck::ExternalReachCheck(QObject* parent)
    : QObject(parent)
    , m_net(std::make_unique<QNetworkAccessManager>())
    , m_serviceTemplate(QString::fromLatin1(DefaultServiceTemplate))
{
}

ExternalReachCheck::~ExternalReachCheck() = default;

void ExternalReachCheck::setServiceTemplate(const QString& urlTemplate)
{
    m_serviceTemplate = urlTemplate.trimmed().isEmpty()
                            ? QString::fromLatin1(DefaultServiceTemplate)
                            : urlTemplate.trimmed();
}

QString ExternalReachCheck::serviceTemplate() const
{
    return m_serviceTemplate;
}

void ExternalReachCheck::start(const QString& host, quint16 port)
{
    if (m_running)
        return;   // One at a time; the result of the first is still coming.

    if (host.trimmed().isEmpty()) {
        ReachResult result;
        result.verdict  = ReachVerdict::NoAddress;
        result.headline = tr("There is no public address to test yet");
        result.detail   = tr("Remote access has to be set up before anything outside "
                             "can reach this computer.");
        result.nextStep = tr("Choose a remote access method in Settings.");

        // Emitted directly rather than queued. There is nothing in flight to order
        // this against, and a caller that has just enabled a button expects it back.
        emit finished(result);
        return;
    }

    m_running = true;
    m_target  = QStringLiteral("%1:%2").arg(host.trimmed(),
                                            QString::number(port));

    // The target goes in as a query value, so it is encoded — otherwise a service
    // template with further parameters after the `%1` would swallow them.
    const QString probe = QStringLiteral("http://%1/").arg(m_target);
    const QString url   = m_serviceTemplate.arg(
        QString::fromUtf8(QUrl::toPercentEncoding(probe)));

    // Two lines, not one. `QNetworkRequest request(QUrl(url));` is the most vexing
    // parse: it declares a function taking a QUrl and returning a QNetworkRequest,
    // and the errors then complain about member access on a function type without
    // ever mentioning the cause. The same note is in DdnsUpdater, where it bit first.
    const QUrl    serviceUrl(url);
    QNetworkRequest request(serviceUrl);

    request.setTransferTimeout(TimeoutMs);

    // Named, because a service choosing to rate-limit or block ought to be able to
    // tell what it is talking to. Anonymous traffic is the first thing such a
    // service blocks wholesale.
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("NestDrive reachability check"));

    qInfo().noquote() << "[Reach] Asking" << QUrl(url).host()
                      << "to connect to" << m_target;

    QNetworkReply* reply = m_net->get(request);

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();

        const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

        const QString error = reply->error() == QNetworkReply::NoError
                                  ? QString()
                                  : reply->errorString();

        // Capped. Some services answer a failed fetch with a full HTML error page,
        // and the markers that matter are at the start of it.
        const QString body = QString::fromUtf8(reply->readAll().left(4096));

        conclude(interpretExternalReach(status, error, body, m_target));
    });
}

void ExternalReachCheck::conclude(const ReachResult& result)
{
    if (!m_running)
        return;

    m_running = false;

    qInfo().noquote() << "[Reach]" << reachVerdictName(result.verdict) << "—"
                      << result.headline;

    emit finished(result);
}

} // namespace core
