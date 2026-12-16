#pragma once

/**
 * @file DdnsUpdater.h
 * @brief Automatically keeps a No-IP DDNS hostname pointing to the current WAN IP.
 *
 * How it works:
 *  1. A QTimer fires every N milliseconds (typically 5 minutes)
 *  2. Each tick calls updateNow() which fetches the current WAN IP from ipify.org
 *  3. If the IP has changed since last check, it sends an HTTP update to No-IP
 *  4. If the IP is the same, nothing happens — no unnecessary API calls
 *
 * Credentials are never hardcoded here — they are injected via setCredentials()
 * which is called from MainWindow using values read from config.ini.
 */

#include <QObject>                  // Base class for all Qt objects — required for signals/slots
#include <QTimer>                   // Provides the repeating timer that triggers IP checks
class QHostInfo;                    // Only a reference is needed in this header; the
                                    // lookup itself lives in the .cpp.

#include <QNetworkAccessManager>    // Qt's HTTP engine — handles all GET requests
#include <QString>                  // Qt's Unicode string class

class DdnsUpdater : public QObject {
    // Q_OBJECT is mandatory — it tells Qt's MOC tool to generate
    // signal/slot wiring code for this class at compile time.
    Q_OBJECT

public:
    /**
     * @brief Constructs the updater. Does NOT start the timer yet.
     * Call setCredentials() then start() to activate.
     * @param parent  Qt parent object — handles memory cleanup automatically
     */
    explicit DdnsUpdater(QObject* parent = nullptr);

    /**
     * @brief Stores No-IP credentials for use in update requests.
     *
     * Must be called before start(). Credentials are read from config.ini
     * via AppConfig — never hardcoded in source.
     *
     * @param updateHostname What to name in the update request. For a No-IP account
     *        login this is the hostname itself; for a DDNS Key it is the keyword
     *        `all.ddnskey.com`, meaning every hostname the key covers.
     * @param publicHostname The address actually shared and served. Used only to
     *        check that it resolves here — which is a different question from whether
     *        the update was accepted, and the one that goes wrong silently. Pass the
     *        same value as @p updateHostname when there is no distinction.
     *
     * @param username  Your No-IP account username
     * @param password  Your No-IP account password
     */
    void setCredentials(const QString& username,
                        const QString& password,
                        const QString& updateHostname,
                        const QString& publicHostname);

    /**
     * @brief Starts the repeating timer and runs an immediate first check.
     *
     * The immediate first check means the hostname is updated at app launch
     * without waiting for the full interval (e.g. 5 minutes) to pass.
     *
     * @param intervalMs  Polling interval in milliseconds (e.g. 5 * 60 * 1000)
     */
    void start(int intervalMs = 5 * 60 * 1000);

    /**
     * @brief Stops the repeating timer.
     * The last known WAN IP is preserved so the next start() call
     * won't send a redundant update if the IP hasn't changed.
     */
    void stop();

signals:
    /**
     * @brief Emitted when No-IP confirms the hostname was updated.
     * Connected in MainWindow.cpp to a qDebug() log lambda.
     * @param ip        The new WAN IP that was registered
     * @param response  The raw response string from No-IP (e.g. "good 1.2.3.4")
     *                  Common values:
     *                  "good 1.2.3.4"  — IP updated successfully
     *                  "nochg 1.2.3.4" — IP unchanged, no update needed
     *                  "nohost"        — Hostname not found in account
     *                  "badauth"       — Wrong username or password
     */
    void updateSucceeded(const QString& ip, const QString& response);

    /**
     * @brief Emitted when any step of the update process fails.
     * Connected in MainWindow.cpp to a qDebug() log lambda.
     * @param error  Human-readable description of what went wrong
     */
    void updateFailed(const QString& error);

    /**
     * @brief No-IP accepted the update, and the hostname still does not resolve to us.
     *
     * The check that exists because its absence cost an evening. A hostname can be
     * configured in a No-IP account as a **Web Redirect** rather than a DNS host. In
     * that mode the update API stores the address and answers `nochg <your ip>` —
     * a complete success by every signal this class had — while the public A record
     * goes on pointing at No-IP's own servers, which HTTP-redirect port 80 to a
     * target typed into their web interface months ago.
     *
     * Nothing in NestDrive could see that. The updater reported success every five
     * minutes, the log agreed, and the published link resolved to an AWS address in
     * Virginia. Resolving the name and comparing is one lookup and settles it.
     *
     * @param detail Ready to show: names the hostname, both addresses, and the
     *        configuration that usually explains the difference.
     */
    void hostnameMismatch(const QString& detail);

    /**
     * @brief The hostname resolves here. Emitted on every confirmed check.
     *
     * The counterpart to hostnameMismatch, and it exists because its absence made that
     * warning permanent: the window stored the mismatch and had nothing to tell it the
     * cause had gone. So an owner who went and fixed the hostname watched the warning
     * stay exactly where it was, with no way to find out whether they had succeeded
     * short of restarting.
     */
    void hostnameResolved(const QString& hostname, const QString& address);

private slots:
    /**
     * @brief Runs one full IP-check-and-update cycle.
     *
     * Called automatically by m_timer on every tick.
     * Also called immediately by start() for an instant first update.
     *
     * Flow:
     *   GET ipify.org → read WAN IP → ask core::planDdnsPush() whether to send
     *   → if changed: GET No-IP update URL → parse response → emit signal
     *   → if same: do nothing
     */
    void updateNow();

    /** Compares the resolved address against the one No-IP accepted. */
    void onHostnameResolved(const QHostInfo& info);

private:
    /**
     * @brief Asks DNS what the hostname actually points at.
     *
     * Only after No-IP has accepted an update, so a failure here is never about
     * credentials. Asynchronous: a blocking lookup on the GUI thread would stall the
     * window for the resolver's timeout.
     */
    void verifyHostname(const QString& expectedIp);

    /// The address No-IP last confirmed, pending the DNS cross-check.
    QString m_expectedIp;

    /**
     * @brief How long to wait before each re-check, before reporting a mismatch.
     *
     * A hostname that has just been updated resolves to its previous address until the
     * old answer expires — the record's own TTL, plus whatever the local and the
     * provider's resolvers are caching on top, plus Qt's own 60-second QHostInfo
     * cache. Checking once, immediately, and then declaring the hostname
     * misconfigured is how this reported a fault on every genuine address change.
     *
     * Widening rather than fixed, so an ordinary propagation delay is caught in thirty
     * seconds while a real misconfiguration is still reported inside half an hour.
     */
    static inline const QList<int> VerifyDelaysMs = {
        30'000, 120'000, 300'000, 900'000
    };

    /// How many ladder steps have been used for the current expected address.
    int m_verifyAttempt = 0;

    /**
     * @brief Whether the last completed cross-check disagreed.
     *
     * Read by core::planDdnsPush(), which treats it as grounds to send the same
     * address again rather than only to display a warning.
     */
    bool m_hostnameResolvesElsewhere = false;

    /**
     * @brief Whether the last attempt ended in updateFailed().
     *
     * The other half of the fix in core::planDdnsPush(). Without it a failure left
     * m_lastConfirmedIp looking published and suppressed every subsequent retry.
     */
    bool m_previousAttemptFailed = false;

    // ── Credentials (loaded from config.ini, never hardcoded) ─────────────────
    QString m_username;   ///< No-IP account username
    QString m_password;   ///< No-IP account password
    /// What the update request names. A hostname, or a DDNS Key keyword.
    QString m_updateHostname;

    /// The address actually shared. What the DNS cross-check resolves.
    QString m_publicHostname;

    // ── State ─────────────────────────────────────────────────────────────────
    /**
     * @brief The address No-IP has actually confirmed. Empty until one has been.
     *
     * Was `m_lastWanIp`, and the rename is the fix: it used to be written just before
     * the request was sent, so it recorded what had been *attempted*. A failed attempt
     * therefore looked identical to a successful one on the next tick, the equality
     * test found nothing to do, and the updater stopped retrying for as long as the
     * address held steady. Written only where No-IP says yes.
     */
    QString m_lastConfirmedIp;

    // ── Qt Infrastructure ─────────────────────────────────────────────────────
    QTimer*                  m_timer; ///< Fires every intervalMs — triggers updateNow()
    QNetworkAccessManager   m_net;  ///< Qt's HTTP engine — reused for all requests.
    ///< Single instance is more efficient than creating
    ///< a new one per request (it manages connection pools).
};
