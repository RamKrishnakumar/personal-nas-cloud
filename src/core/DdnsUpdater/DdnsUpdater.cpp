#include "DdnsUpdater.h"

#include "core/Net/ConnectionCheck.h"

#include <QCoreApplication>
#include <QHostAddress>
#include <QHostInfo>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QUrlQuery>
#include <QDebug>

// ─────────────────────────────────────────────────────────────────────────────
// External service used to discover the current WAN IP.
// ipify.org is a free, stable, widely-used public IP detection API.
// Returns a plain text IPv4 address e.g. "117.247.29.111"
//
// Shared with core::ConnectionCheck rather than declared twice. That check works by
// comparing this answer against what the router believes its own address is, so if
// the two ever consulted different services a disagreement between them would look
// like carrier-grade NAT when it was only two providers' opinions.
// ─────────────────────────────────────────────────────────────────────────────
static const QString WAN_IP_SERVICE =
    QString::fromLatin1(core::PublicAddressService);

// ─────────────────────────────────────────────────────────────────────────────
// No-IP's official DDNS update endpoint.
// Uses DynDNS protocol v2 — same format used by most routers and DDNS clients.
// Reference: https://www.noip.com/integrate/request
// ─────────────────────────────────────────────────────────────────────────────
static const QString NOIP_UPDATE_URL = "https://dynupdate.no-ip.com/nic/update";

// ─────────────────────────────────────────────────────────────────────────────
// No-IP requires a descriptive User-Agent identifying your app.
// Format: "AppName/Version contact@email.com"
// Without this, No-IP may block requests as anonymous/bot traffic.
// ─────────────────────────────────────────────────────────────────────────────
// The version came from a literal that said 0.4 for the whole of v0.6 and v0.7.
// No-IP uses this to identify misbehaving clients and rate-limit them, so reporting
// a version three releases out of date is the opposite of what it is for.
//
// The contact address is still a placeholder. No-IP's specification asks for a real
// one and would be entitled to block a client without it; that is a decision for
// whoever owns the account, not something to invent here.
static QByteArray userAgent()
{
    const QString version = QCoreApplication::applicationVersion();

    return QStringLiteral("NestDrive/%1 nestdrive-app@example.com")
        .arg(version.isEmpty() ? QStringLiteral("0") : version)
        .toLatin1();
}

// ─────────────────────────────────────────────────────────────────────────────

DdnsUpdater::DdnsUpdater(QObject* parent)
    : QObject(parent)
    , m_timer(new QTimer(this))
{
    // Wire the timer's timeout signal to our updateNow() slot.
    // Every time the timer fires, we run a fresh IP check cycle.
    connect(m_timer, &QTimer::timeout, this, &DdnsUpdater::updateNow);
}

// ─────────────────────────────────────────────────────────────────────────────

void DdnsUpdater::setCredentials(const QString& username,
                                 const QString& password,
                                 const QString& updateHostname,
                                 const QString& publicHostname)
{
    m_username       = username;
    m_password       = password;
    m_updateHostname = updateHostname;
    m_publicHostname = publicHostname;

    // Both logged, because when they differ that is the whole configuration and it
    // is not guessable from anything else in the log. Never the password.
    if (m_updateHostname == m_publicHostname) {
        qDebug() << "[DDNS] Credentials set for hostname:" << m_publicHostname;
    } else {
        qInfo() << "[DDNS] Updating" << m_updateHostname
                << "— the shared address is" << m_publicHostname;
    }
}

// ─────────────────────────────────────────────────────────────────────────────

void DdnsUpdater::start(int intervalMs)
{
    qDebug() << "[DDNS] Starting updater. Check interval:"
             << intervalMs / 1000 << "seconds";

    // Start the repeating timer — fires every intervalMs milliseconds
    m_timer->start(intervalMs);

    // Run an immediate check right now instead of waiting
    // for the first timer tick (which could be 5 mins away)
    updateNow();
}

// ─────────────────────────────────────────────────────────────────────────────

void DdnsUpdater::stop()
{
    qDebug() << "[DDNS] Updater stopped.";
    m_timer->stop();
    // m_lastWanIp is intentionally preserved so next start()
    // doesn't fire a redundant update if IP hasn't changed
}

// ─────────────────────────────────────────────────────────────────────────────

void DdnsUpdater::updateNow()
{
    qDebug() << "[DDNS] Checking current WAN IP via ipify.org...";

    // ── Step 1: Fetch current WAN IP from ipify.org ───────────────────────────
    // FIX: Split into two lines to avoid C++ "Most Vexing Parse".
    // Writing QNetworkRequest req(QUrl(WAN_IP_SERVICE)) in one line makes the
    // compiler think 'req' is a function declaration, not a variable.
    // Two named variables remove all ambiguity.
    QUrl wanIpUrl(WAN_IP_SERVICE);          // Build the URL object first
    QNetworkRequest req(wanIpUrl);          // Then pass it to QNetworkRequest

    // Send GET request — reply is a heap object owned by Qt, we must deleteLater()
    auto* reply = m_net.get(req);

    // Qt calls this lambda automatically when ipify.org responds.
    // 'reply' is explicitly captured so the lambda can read data and clean up.
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {

        // Guard: check for network errors before reading data
        if (reply->error() != QNetworkReply::NoError) {
            qDebug() << "[DDNS] Failed to fetch WAN IP:" << reply->errorString();
            emit updateFailed("WAN IP fetch failed: " + reply->errorString());
            reply->deleteLater(); // Always clean up Qt network reply objects
            return;
        }

        // Read the plain text IP from ipify's response body
        QString wanIp = QString::fromUtf8(reply->readAll()).trimmed();
        reply->deleteLater(); // Done reading — schedule deletion

        if (wanIp.isEmpty()) {
            qDebug() << "[DDNS] ipify returned empty response.";
            emit updateFailed("Empty WAN IP response from ipify.org");
            return;
        }

        qDebug() << "[DDNS] Current WAN IP:" << wanIp;

        // ── Step 2: Compare with last known IP ────────────────────────────────
        // If IP hasn't changed, skip the No-IP update entirely.
        // This avoids unnecessary API calls and prevents rate limiting.
        if (wanIp == m_lastWanIp) {
            qDebug() << "[DDNS] IP unchanged (" << wanIp << ") — skipping update.";
            return;
        }

        // IP has changed — cache the new one and push update to No-IP
        qDebug() << "[DDNS] IP changed from" << m_lastWanIp
                 << "to" << wanIp << "— sending update to No-IP...";
        m_lastWanIp = wanIp;

        // ── Step 3: Build the No-IP update URL with query parameters ──────────
        // Final URL format: /nic/update?hostname=nestdrive.ddns.org&myip=1.2.3.4
        QUrl updateUrl(NOIP_UPDATE_URL);
        QUrlQuery query;
        query.addQueryItem("hostname", m_updateHostname);
        query.addQueryItem("myip",     wanIp);
        updateUrl.setQuery(query);

        // Same fix applied here too — named variable avoids vexing parse
        QNetworkRequest updateReq(updateUrl);

        // ── Step 4: Build the Basic Auth header ───────────────────────────────
        // No-IP uses HTTP Basic Auth: Authorization: Basic Base64("user:pass")
        // Base64 is NOT encryption — it's just encoding. The real security
        // comes from HTTPS (TLS) encrypting the entire request in transit.
        QByteArray credentials = (m_username + ":" + m_password).toUtf8();
        QByteArray authHeader  = "Basic " + credentials.toBase64();

        updateReq.setRawHeader("Host",          "dynupdate.no-ip.com");
        updateReq.setRawHeader("Authorization", authHeader);
        updateReq.setRawHeader("User-Agent",    userAgent());

        // ── Step 5: Send the update request to No-IP ─────────────────────────
        auto* updateReply = m_net.get(updateReq);
        connect(updateReply, &QNetworkReply::finished,
                this, [this, updateReply, wanIp]() {

                    if (updateReply->error() != QNetworkReply::NoError) {
                        qDebug() << "[DDNS] No-IP request failed:"
                                 << updateReply->errorString();
                        emit updateFailed("No-IP update failed: "
                                          + updateReply->errorString());
                        updateReply->deleteLater();
                        return;
                    }

                    // ── Step 6: Parse No-IP's response string ─────────────────────────
                    // "good 1.2.3.4"  → success, IP was updated
                    // "nochg 1.2.3.4" → IP already correct, no change needed (still OK)
                    // "nohost"         → hostname not found in your No-IP account
                    // "badauth"        → wrong username or password
                    // "abuse"          → account flagged, update requests being blocked
                    QString response = QString::fromUtf8(updateReply->readAll()).trimmed();
                    updateReply->deleteLater();

                    qDebug() << "[DDNS] No-IP response:" << response;

                    if (response.startsWith("good") || response.startsWith("nochg")) {
                        // Both mean No-IP accepted it. Note what that does and does
                        // not establish: the account owns the hostname, the password
                        // was right, and the stored address is now wanIp. It says
                        // nothing about what the hostname resolves to, which is a
                        // separate question with its own answer — see
                        // verifyHostname().
                        emit updateSucceeded(wanIp, response);
                        verifyHostname(wanIp);
                    } else {
                        // Any other response is an error — log it for debugging
                        emit updateFailed("No-IP returned: " + response);
                    }
                });
    });
}

void DdnsUpdater::verifyHostname(const QString& expectedIp)
{
    m_expectedIp = expectedIp;

    // Asynchronous, and with `this` as the receiver so a lookup still in flight when
    // this object goes away cannot deliver into freed memory.
    QHostInfo::lookupHost(m_publicHostname, this, &DdnsUpdater::onHostnameResolved);
}

void DdnsUpdater::onHostnameResolved(const QHostInfo& info)
{
    if (info.error() != QHostInfo::NoError) {
        // Not treated as a mismatch. A resolver that cannot answer right now is an
        // ordinary transient, and claiming the hostname is misconfigured on the
        // strength of it would be worse than saying nothing.
        qDebug() << "[DDNS] Could not resolve" << m_publicHostname << "to check it:"
                 << info.errorString();
        return;
    }

    QStringList resolved;
    for (const QHostAddress& address : info.addresses()) {
        if (address.protocol() == QAbstractSocket::IPv4Protocol)
            resolved << address.toString();
    }

    if (resolved.isEmpty() || resolved.contains(m_expectedIp)) {
        qInfo().noquote() << "[DDNS] ✅" << m_publicHostname << "resolves to"
                          << resolved.join(QStringLiteral(", "));
        return;
    }

    // Deliberately long, and it names the configuration rather than only the
    // symptom. A hostname resolving somewhere else after a successful update has one
    // overwhelmingly common cause, and somebody looking at this message needs to be
    // sent to the right page of the right website — not left to work out that "DNS
    // mismatch" means "you picked the wrong record type two months ago".
    const QString detail =
        tr("No-IP accepted the update for %1 and recorded %2, but the name resolves "
           "to %3 — so every link built from it reaches somewhere else.\n\n"
           "The usual cause is the hostname being set up as a Web Redirect (or Port 80 "
           "Redirect) instead of a DNS Host (A) record. A redirect stores the address "
           "you send and still points the name at No-IP's own servers, which forward "
           "port 80 to a target typed into their website — so an update can succeed "
           "for ever while the name never points here.\n\n"
           "Fix it at no-ip.com: open the hostname and change its type to "
           "DNS Host (A).")
            .arg(m_publicHostname, m_expectedIp, resolved.join(QStringLiteral(", ")));

    qWarning().noquote() << "[DDNS] ⚠️" << detail;
    emit hostnameMismatch(detail);
}
