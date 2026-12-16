#pragma once

#include <QList>
#include <QString>

#include "core/Remote/RemoteMethod.h"

class AppConfig;

namespace core {

/**
 * @brief Every setting the Settings dialog shows, as plain data.
 *
 * ### Why this is not just AppConfig
 *
 * A dialog that wrote straight through to AppConfig would apply each field as it was
 * edited, so cancelling would leave half the changes in place and a validation
 * failure would leave an inconsistent file. This is the edited copy: it is read out
 * of AppConfig when the dialog opens, validated as a whole, and written back only
 * once everything in it is acceptable.
 *
 * It also puts the rules somewhere a test can reach. The dialog is in the executable
 * target, which no test links; this is in nestdrive_core, which they all can — the
 * same reasoning that moved the TLS loader out of FileServer, and for the same
 * reason: three defects had accumulated in code no test could see.
 */
struct SettingsDraft
{
    // ── Storage and server ───────────────────────────────────────────────────
    QString nasRoot;
    int     port = 9090;

    // ── Remote access ────────────────────────────────────────────────────────
    RemoteMethod method = RemoteMethod::Auto;

    /**
     * @brief The owner's own answer about this connection, when detection cannot tell.
     *
     * Unknown means "let detection decide", which is right almost always. The
     * override matters in exactly one situation, and it is a situation that happens:
     * the router will not report its address over UPnP, so core::classifyConnection()
     * answers Unknown, and core::resolveRemoteMethod() then refuses the public link
     * because an unconfirmed guess towards Public produces a link that times out.
     *
     * The owner can settle it in a way NestDrive cannot — by comparing the WAN
     * address on the router's admin page against what a site like whatismyip.com
     * reports. Until v0.7 recording that answer meant hand-editing config.ini, which
     * on an installed Windows build was a file in Program Files that could not be
     * written. So the one setting that unblocks the public link was the one setting
     * that was unreachable.
     */
    ConnectionType connectionType = ConnectionType::Unknown;

    /**
     * @brief Whether to search for the tailscale binary rather than be told.
     *
     * Stored as an empty tailscalePath, which is what AppConfig has always treated as
     * "look beside the application, then on PATH". Kept as its own flag here so the
     * dialog can grey the field out and show what was found, instead of presenting an
     * empty box that looks like a missing setting.
     */
    bool    autoDetectTailscale = true;
    QString tailscalePath;

    bool    useTailscaleCert = true;
    QString tailscaleCertPath;
    QString tailscaleKeyPath;
    int     certRenewDays = 14;

    // ── Public link ──────────────────────────────────────────────────────────

    /** The address that is shared, served and certified. See AppConfig. */
    QString ddnsHostname;

    /**
     * @brief What to name in the update request, or empty to use ddnsHostname.
     *
     * Only non-empty for a No-IP DDNS Key, where it is the literal keyword
     * `all.ddnskey.com`. See AppConfig::ddnsUpdateHostname() for why the two cannot
     * be one field.
     */
    QString ddnsUpdateHostname;

    QString ddnsUsername;

    /** Never logged, never shown, never put in a diagnostic. */
    QString ddnsPassword;

    bool    useHttps = false;
    QString certPath;
    QString keyPath;
    bool    upnpPortForward = false;

    /**
     * @brief Whether to record qDebug too, which includes a line per HTTP request.
     *
     * No validation rule: there is no way to set this wrongly. It is here rather than
     * read straight from AppConfig so that turning it on goes through the same Save
     * as everything else, and so the dialog has one source of truth.
     */
    bool    verboseDiagnostics = false;

    // ── Email notifications ──────────────────────────────────────────────────
    //
    // The owner's own mailbox, because there is no free service a published desktop
    // binary can send through on their behalf: a key compiled into one is extracted
    // and then spends somebody else's quota. See core::SmtpAccount.

    bool    emailNotifications = false;
    QString emailRecipient;

    QString smtpHost;
    int     smtpPort = 587;

    /** `starttls`, `tls` or `none`. See core::smtp::Security. */
    QString smtpSecurity = QStringLiteral("starttls");

    QString smtpUsername;

    /** Never logged, never shown, never put in a diagnostic. */
    QString smtpPassword;

    /** The From address. Empty means "use smtpUsername", which is the usual case. */
    QString emailSender;

    static SettingsDraft fromConfig(const AppConfig& config);

    /**
     * @brief Writes every field. Does not save; the caller decides when to sync.
     *
     * All or nothing by construction: validateSettings() is expected to have passed
     * before this is called, so there is no path that writes some fields and then
     * discovers a problem with the rest.
     */
    void applyTo(AppConfig& config) const;
};

/** Which control an inline error belongs beside. */
enum class SettingsField
{
    NasRoot,
    Port,
    TailscalePath,
    TailscaleCertPath,
    TailscaleKeyPath,
    CertRenewDays,
    DdnsHostname,
    DdnsUpdateHostname,
    DdnsUsername,
    DdnsPassword,
    CertPath,
    KeyPath,
    EmailRecipient,
    SmtpHost,
    SmtpPort,
    SmtpUsername,
    SmtpPassword,
    EmailSender,
};

/**
 * @brief Whether @p text could be an email address.
 *
 * Deliberately permissive: one `@`, something either side of it, a dot in the
 * domain, no spaces. A full RFC 5322 check would reject addresses that work and
 * accept ones that do not, and the authoritative test is whether the mail arrives —
 * which is what the "Send a test email" button is for. This only catches the
 * mistakes worth catching before a connection is attempted.
 */
bool looksLikeEmailAddress(const QString& text);

struct SettingsProblem
{
    SettingsField field;
    QString       message;
};

/**
 * @brief Everything wrong with @p draft, or an empty list.
 *
 * All problems at once rather than the first: a dialog that reports one error per
 * press makes the owner save four times to find out about four mistakes.
 *
 * Existence is checked only for absolute paths. A relative one is resolved later by
 * core::resolveTlsPath(), which looks beside the executable and then in the per-user
 * directory, so judging it here against the working directory would reject the
 * defaults that do work.
 */
QList<SettingsProblem> validateSettings(const SettingsDraft& draft);

/**
 * @brief Whether @p text could be a DNS hostname.
 *
 * Deliberately permissive about which names exist and strict about which strings are
 * names at all. The failure this prevents is a URL pasted into the hostname box —
 * "https://nestdrive.ddns.net:9090" — which produces a DDNS update that fails
 * authentication every five minutes until No-IP blocks the account.
 */
bool looksLikeHostname(const QString& text);

/**
 * @brief Whether moving from @p before to @p after needs the server restarted.
 *
 * The port and the certificate are fixed for the lifetime of a listener, so changing
 * either while one is up has no effect until it is replaced — and a dialog that
 * accepts a new port and goes on serving the old one is worse than one that says so.
 *
 * The storage folder is deliberately not in this list: the router holds it by
 * reference and picks up a change immediately.
 */
bool needsServerRestart(const SettingsDraft& before, const SettingsDraft& after);

} // namespace core
