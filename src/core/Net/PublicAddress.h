#pragma once

#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QTimer>

namespace core {

/**
 * @file PublicAddress.h
 * @brief Keeps track of the address the internet sees this household at.
 *
 * ### Why this is separate from DdnsUpdater
 *
 * Both ask the same service the same question, and for a while that seemed like
 * duplication worth avoiding. It is not, because they answer to different owners:
 *
 *   - `DdnsUpdater` knows the address in order to *publish* it to No-IP. It only runs
 *     when DDNS credentials are configured, and it stops when they are not.
 *   - This knows the address in order to *show* it and to say when it moved. That has
 *     to keep working for somebody who publishes their hostname by some other means —
 *     No-IP's own client, their router's built-in DDNS, or not at all.
 *
 * The second case is not hypothetical: it is what the owner of this project ended up
 * doing. With the two coupled, turning off NestDrive's DDNS updater also turned off
 * its only idea of what the public address was, which took the bare-address link and
 * the "your address changed" email with it.
 *
 * ### Why it polls rather than waiting to be told
 *
 * Nothing tells it. A provider reassigning a dynamic address does not notify the
 * household, the router does not announce it, and the machine's own interfaces are
 * unchanged — the address that moved is one hop further out than anything this process
 * can observe. Asking an outside service at intervals is the only method available,
 * which is also why `core::PublicAddressService` is shared with ConnectionCheck: two
 * services disagreeing would look like a changed address.
 */
class PublicAddressWatcher : public QObject
{
    Q_OBJECT

public:
    /**
     * Five minutes, matching DdnsUpdater.
     *
     * Chosen to be frequent enough that an email about a changed address arrives while
     * it is still useful, and rare enough to stay well inside what a free service will
     * answer without complaint. A dynamic address typically holds for hours or days.
     */
    static constexpr int DefaultIntervalMs = 5 * 60 * 1000;

    /** Short, because a check that is still running when the next is due is useless. */
    static constexpr int TimeoutMs = 15'000;

    explicit PublicAddressWatcher(QObject* parent = nullptr);

    /**
     * @brief Points the watcher at a different service.
     *
     * Exists for the test suite, which serves a plain-text address from a local
     * socket. Empty restores core::PublicAddressService. The same escape hatch as
     * ExternalReachCheck::setServiceTemplate(), and for the same reason: a class whose
     * only behaviour is an HTTP request is untestable without one.
     */
    void setServiceUrl(const QString& url);

    /** Starts polling, with an immediate first check. */
    void start(int intervalMs = DefaultIntervalMs);

    void stop();

    /** Runs one check now, without disturbing the schedule. */
    void checkNow();

    /** The last address read, or empty if none has been. */
    QString address() const { return m_address; }

signals:
    /**
     * @brief The address differs from the one previously seen.
     *
     * @param previous Empty on the first successful read, which is how a caller tells
     *        "this is the address" from "the address moved" — the two deserve
     *        different wording in an email and the distinction cannot be recovered
     *        later.
     */
    void addressChanged(const QString& address, const QString& previous);

    /** Every successful read, whether or not it differed. For the log. */
    void addressConfirmed(const QString& address);

    /**
     * @brief The service could not be reached, or said something unusable.
     *
     * Not treated as "the address has gone": a service that is down must never make
     * the window claim the household has no public address, because the overwhelmingly
     * likely truth is that it has the same one as a minute ago.
     */
    void lookupFailed(const QString& error);

private:
    QString m_address;
    QString m_serviceUrl;

    QTimer                m_timer;
    QNetworkAccessManager m_net;

    /// Guards against a slow reply overlapping the next scheduled check.
    bool m_inFlight = false;
};

/**
 * @brief Reads an address out of a service's reply body. Pure.
 *
 * ipify returns a bare address and nothing else, which makes this look unnecessary
 * until something goes wrong: a captive portal answers with an HTML login page, a
 * proxy answers with its own address, and an NXDOMAIN-hijacking resolver — which this
 * project has met — answers with an advertisement. All three produce a 200, and
 * treating any of them as an address publishes nonsense.
 *
 * Returns empty unless the body is exactly one IPv4 or IPv6 address.
 */
QString parsePublicAddress(const QByteArray& body);

/**
 * @brief The URL to open for an address with no hostname in front of it. Pure.
 *
 * Always `http`, and that is not an oversight. No public certificate authority will
 * issue for a bare IP address, so an `https` link to one cannot be anything but a
 * browser warning — which is worse than plain HTTP, because it trains whoever is being
 * sent the link to click through the warning that distinguishes a real interception
 * from an expected one.
 *
 * Empty when @p address is empty, so a caller can use the result as its own test for
 * whether there is a link to show.
 */
QString directAddressUrl(const QString& address, quint16 port);

} // namespace core
