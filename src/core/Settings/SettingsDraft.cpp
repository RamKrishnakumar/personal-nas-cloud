#include "core/Settings/SettingsDraft.h"

#include "core/AppConfig/AppConfig.h"

#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QRegularExpression>

namespace core {

SettingsDraft SettingsDraft::fromConfig(const AppConfig& config)
{
    SettingsDraft draft;

    draft.nasRoot = config.nasRoot();
    draft.port    = config.serverPort();
    draft.method  = remoteMethodFromString(config.remoteMethod());
    draft.connectionType = connectionTypeFromString(config.connectionType());

    draft.tailscalePath        = config.tailscalePath();
    draft.autoDetectTailscale  = draft.tailscalePath.isEmpty();
    draft.useTailscaleCert     = config.useTailscaleCert();
    draft.tailscaleCertPath    = config.tailscaleCertPath();
    draft.tailscaleKeyPath     = config.tailscaleKeyPath();
    draft.certRenewDays        = config.certRenewDays();

    draft.ddnsHostname       = config.ddnsHostname();
    draft.ddnsUpdateHostname = config.ddnsUpdateHostname();
    draft.ddnsUsername       = config.ddnsUsername();
    draft.ddnsPassword       = config.ddnsPassword();

    draft.useHttps        = config.useHttps();
    draft.certPath        = config.certPath();
    draft.keyPath         = config.keyPath();
    draft.upnpPortForward = config.upnpPortForward();

    draft.verboseDiagnostics = config.verboseDiagnostics();

    draft.emailNotifications = config.emailNotifications();
    draft.emailRecipient     = config.emailRecipient();
    draft.smtpHost           = config.smtpHost();
    draft.smtpPort           = config.smtpPort();
    draft.smtpSecurity       = config.smtpSecurity();
    draft.smtpUsername       = config.smtpUsername();
    draft.smtpPassword       = config.smtpPassword();

    // Read raw rather than through emailSender(), which falls back to the username.
    // The dialog has to show this box empty when nothing was entered, or the owner
    // cannot tell a deliberate alias from the default and clearing it is impossible.
    draft.emailSender = config.emailSender() == config.smtpUsername()
                            ? QString()
                            : config.emailSender();

    return draft;
}

void SettingsDraft::applyTo(AppConfig& config) const
{
    config.setNasRoot(nasRoot);
    config.setServerPort(static_cast<quint16>(port));
    config.setRemoteMethod(remoteMethodToString(method));
    config.setConnectionType(connectionTypeToString(connectionType));

    // Auto-detection is the absence of a path, which is how AppConfig has always
    // read it. Writing the detected path instead would freeze today's answer into
    // the file, so a Tailscale update that moved its binary would then be reported
    // as a misconfigured path.
    config.setTailscalePath(autoDetectTailscale ? QString() : tailscalePath);

    config.setUseTailscaleCert(useTailscaleCert);
    config.setTailscaleCertPath(tailscaleCertPath);
    config.setTailscaleKeyPath(tailscaleKeyPath);
    config.setCertRenewDays(certRenewDays);

    config.setDdnsHostname(ddnsHostname);
    config.setDdnsUpdateHostname(ddnsUpdateHostname);
    config.setDdnsUsername(ddnsUsername);
    config.setDdnsPassword(ddnsPassword);

    config.setUseHttps(useHttps);
    config.setCertPath(certPath);
    config.setKeyPath(keyPath);
    config.setUpnpPortForward(upnpPortForward);

    config.setVerboseDiagnostics(verboseDiagnostics);

    config.setEmailNotifications(emailNotifications);
    config.setEmailRecipient(emailRecipient);
    config.setSmtpHost(smtpHost);
    config.setSmtpPort(static_cast<quint16>(smtpPort));
    config.setSmtpSecurity(smtpSecurity);
    config.setSmtpUsername(smtpUsername);
    config.setSmtpPassword(smtpPassword);
    config.setEmailSender(emailSender);
}

bool looksLikeEmailAddress(const QString& text)
{
    const QString value = text.trimmed();

    if (value.isEmpty() || value.size() > 254 || value.contains(QLatin1Char(' ')))
        return false;

    // One @, something before it, and a dotted domain after it. Permissive on
    // purpose — see the header. The real test is whether the message arrives, which
    // is what the test button is for.
    static const QRegularExpression pattern(
        QStringLiteral("^[^@\\s]+@[^@\\s]+\\.[^@\\s]+$"));

    return pattern.match(value).hasMatch();
}

bool looksLikeHostname(const QString& text)
{
    const QString value = text.trimmed();

    if (value.isEmpty() || value.size() > 253)
        return false;

    // Rejects a URL, a path, a port suffix, an email address and a space — the five
    // things people actually type into a hostname box.
    static const QRegularExpression pattern(
        QStringLiteral("^(?!-)[A-Za-z0-9-]{1,63}(?<!-)"
                       "(\\.(?!-)[A-Za-z0-9-]{1,63}(?<!-))*$"));

    return pattern.match(value).hasMatch();
}

namespace {

/** True when @p path names something we can judge, and it is not there. */
bool absoluteAndMissing(const QString& path)
{
    const QString value = path.trimmed();
    return !value.isEmpty() && QDir::isAbsolutePath(value) && !QFileInfo::exists(value);
}

} // namespace

QList<SettingsProblem> validateSettings(const SettingsDraft& draft)
{
    QList<SettingsProblem> problems;

    const auto add = [&problems](SettingsField field, const QString& message) {
        problems.append(SettingsProblem{ field, message });
    };

    // ── Storage ──────────────────────────────────────────────────────────────
    const QString root = draft.nasRoot.trimmed();
    if (root.isEmpty()) {
        add(SettingsField::NasRoot,
            QObject::tr("Choose the folder you want to share."));
    } else if (!QFileInfo(root).isDir()) {
        // Checked rather than accepted and warned about later. A root that does not
        // exist leaves the window showing the home directory while the server serves
        // nothing, which reads as the library having been emptied.
        add(SettingsField::NasRoot,
            QObject::tr("There is no folder at %1.").arg(root));
    }

    // ── Port ─────────────────────────────────────────────────────────────────
    if (draft.port < 1 || draft.port > 65535) {
        add(SettingsField::Port,
            QObject::tr("The port has to be between 1 and 65535."));
    } else if (draft.port < 1024) {
#ifndef Q_OS_WIN
        // A real refusal on macOS and Linux, where binding below 1024 needs root —
        // and the failure arrives later, as a listen error that says only
        // "permission denied".
        add(SettingsField::Port,
            QObject::tr("Ports below 1024 are reserved and need administrator "
                        "rights on this system. Use 9090, or anything above 1024."));
#endif
    }

    // ── Tailscale ────────────────────────────────────────────────────────────
    if (!draft.autoDetectTailscale) {
        const QString path = draft.tailscalePath.trimmed();
        if (path.isEmpty()) {
            add(SettingsField::TailscalePath,
                QObject::tr("Either tick Detect automatically or give the path to "
                            "the tailscale program."));
        } else if (absoluteAndMissing(path)) {
            add(SettingsField::TailscalePath,
                QObject::tr("There is no file at %1.").arg(path));
        } else if (!QDir::isAbsolutePath(path)) {
            add(SettingsField::TailscalePath,
                QObject::tr("Give the full path to the program, starting from the "
                            "root of the drive."));
        }
    }

    if (draft.certRenewDays < 1 || draft.certRenewDays > 89) {
        // 89 rather than 90: a threshold equal to the certificate's whole lifetime
        // means every check finds it due, which turns a daily no-op into a daily
        // request to Let's Encrypt.
        add(SettingsField::CertRenewDays,
            QObject::tr("Renew between 1 and 89 days before expiry. Certificates "
                        "last 90 days; 14 is the default."));
    }

    if (draft.tailscaleCertPath.trimmed().isEmpty()) {
        add(SettingsField::TailscaleCertPath,
            QObject::tr("NestDrive needs somewhere to keep the certificate it "
                        "manages."));
    }

    if (draft.tailscaleKeyPath.trimmed().isEmpty()) {
        add(SettingsField::TailscaleKeyPath,
            QObject::tr("NestDrive needs somewhere to keep the private key it "
                        "manages."));
    }

    // The invariant the whole two-pairs-of-files design exists to hold, checked here
    // so it cannot be broken from the Advanced section. NestDrive rewrites its own
    // pair whenever the certificate is renewed; pointing them at the owner's
    // certificate would destroy a file it has no business touching — and the renewal
    // that did it would be a scheduled one, happening unattended weeks later.
    const auto collides = [&draft](const QString& managed) {
        const QString value = managed.trimmed();
        if (value.isEmpty())
            return false;

        return value == draft.certPath.trimmed() || value == draft.keyPath.trimmed();
    };

    if (collides(draft.tailscaleCertPath)) {
        add(SettingsField::TailscaleCertPath,
            QObject::tr("This has to be a different file from your own certificate. "
                        "NestDrive rewrites the file named here when it renews, "
                        "which would destroy yours."));
    }

    if (collides(draft.tailscaleKeyPath)) {
        add(SettingsField::TailscaleKeyPath,
            QObject::tr("This has to be a different file from your own private key, "
                        "for the same reason."));
    }

    if (draft.tailscaleCertPath.trimmed() == draft.tailscaleKeyPath.trimmed()
        && !draft.tailscaleCertPath.trimmed().isEmpty()) {
        add(SettingsField::TailscaleKeyPath,
            QObject::tr("The certificate and the key cannot be the same file."));
    }

    // ── Public link ──────────────────────────────────────────────────────────
    const QString hostname = draft.ddnsHostname.trimmed();
    const QString username = draft.ddnsUsername.trimmed();
    const bool    hasPassword = !draft.ddnsPassword.isEmpty();

    if (draft.method == RemoteMethod::Public && hostname.isEmpty()) {
        add(SettingsField::DdnsHostname,
            QObject::tr("A public link needs a hostname: a certificate cannot be "
                        "issued for a bare address, so browsers would warn about "
                        "every visit."));
    }

    if (!hostname.isEmpty() && !looksLikeHostname(hostname)) {
        add(SettingsField::DdnsHostname,
            QObject::tr("Enter the name on its own, like nestdrive.ddns.net — no "
                        "https://, no port and no trailing path."));
    }

    // The specific mistake No-IP's own instructions lead to. Their DDNS Key setup
    // tells you to enter `all.ddnskey.com` as the hostname, which is correct for the
    // update request and wrong for everything else: it is a keyword meaning "every
    // hostname this key covers", and it belongs to No-IP. Accepting it here produced
    // working DDNS updates and a published link pointing at somebody else's domain.
    if (hostname.compare(QLatin1String("all.ddnskey.com"), Qt::CaseInsensitive) == 0) {
        add(SettingsField::DdnsHostname,
            QObject::tr("all.ddnskey.com is No-IP's keyword for the update request, "
                        "not an address anyone can open. Put your own hostname here — "
                        "the one you created in your No-IP account — and put "
                        "all.ddnskey.com in Hostname to update below."));
    }

    const QString updateHostname = draft.ddnsUpdateHostname.trimmed();

    if (!updateHostname.isEmpty() && !looksLikeHostname(updateHostname)) {
        add(SettingsField::DdnsUpdateHostname,
            QObject::tr("Enter a name on its own — either all.ddnskey.com for a "
                        "No-IP DDNS Key, or a group name. Leave it empty to update "
                        "the hostname above."));
    }

    // All three or none. Two of the three starts an updater that authenticates
    // every five minutes and fails every time, and No-IP blocks accounts for that.
    const bool anyDdns = !hostname.isEmpty() || !username.isEmpty() || hasPassword;

    if (anyDdns && username.isEmpty()) {
        add(SettingsField::DdnsUsername,
            QObject::tr("Needed to update the hostname. Leave all three DDNS fields "
                        "empty to switch updating off."));
    }

    if (anyDdns && !hasPassword) {
        add(SettingsField::DdnsPassword,
            QObject::tr("Needed to update the hostname. Leave all three DDNS fields "
                        "empty to switch updating off."));
    }

    if (anyDdns && hostname.isEmpty()) {
        add(SettingsField::DdnsHostname,
            QObject::tr("Needed to update the hostname. Leave all three DDNS fields "
                        "empty to switch updating off."));
    }

    // ── Email notifications ──────────────────────────────────────────────────
    //
    // Checked only when switched on. Half-filled boxes with the feature off are
    // somebody part-way through setting it up, and refusing to save that would mean
    // they could not close the dialog without losing what they had typed.
    if (draft.emailNotifications) {
        const QString recipient = draft.emailRecipient.trimmed();

        if (recipient.isEmpty()) {
            add(SettingsField::EmailRecipient,
                QObject::tr("Switching notifications on needs an address to send "
                            "them to."));
        } else if (!looksLikeEmailAddress(recipient)) {
            add(SettingsField::EmailRecipient,
                QObject::tr("That does not look like an email address."));
        }

        if (draft.smtpHost.trimmed().isEmpty()) {
            add(SettingsField::SmtpHost,
                QObject::tr("The outgoing mail server is needed — smtp.gmail.com for "
                            "a Google account, for instance."));
        }

        if (draft.smtpPort < 1 || draft.smtpPort > 65535) {
            add(SettingsField::SmtpPort,
                QObject::tr("Must be between 1 and 65535. 587 for STARTTLS, 465 for "
                            "TLS."));
        }

        // A username without a password authenticates as nothing and is refused by
        // the server with a message that names neither field. The reverse is
        // likelier still: a password pasted in and the username forgotten.
        const bool hasUser = !draft.smtpUsername.trimmed().isEmpty();
        const bool hasPass = !draft.smtpPassword.isEmpty();

        if (hasPass && !hasUser) {
            add(SettingsField::SmtpUsername,
                QObject::tr("Needed alongside the password."));
        }

        if (hasUser && !hasPass) {
            add(SettingsField::SmtpPassword,
                QObject::tr("Needed alongside the username. For Google and most "
                            "others this is an app password, not the password you "
                            "sign in with."));
        }

        // Only when given. Empty means "use the username", which is right for an
        // ordinary mailbox and is the common case.
        const QString sender = draft.emailSender.trimmed();

        if (!sender.isEmpty() && !looksLikeEmailAddress(sender)) {
            add(SettingsField::EmailSender,
                QObject::tr("That does not look like an email address. Leave it "
                            "empty to send as the username above."));
        }

        if (!hasUser && sender.isEmpty()) {
            add(SettingsField::EmailSender,
                QObject::tr("With no username there is nothing to send as. Enter "
                            "the address the mail should come from."));
        }
    }

    // ── The owner's own certificate ──────────────────────────────────────────
    if (draft.useHttps) {
        if (draft.certPath.trimmed().isEmpty()) {
            add(SettingsField::CertPath,
                QObject::tr("HTTPS with your own certificate needs the certificate "
                            "file."));
        } else if (absoluteAndMissing(draft.certPath)) {
            add(SettingsField::CertPath,
                QObject::tr("There is no file at %1. The server would refuse to "
                            "start.")
                    .arg(draft.certPath.trimmed()));
        }

        if (draft.keyPath.trimmed().isEmpty()) {
            add(SettingsField::KeyPath,
                QObject::tr("HTTPS with your own certificate needs the private key "
                            "file."));
        } else if (absoluteAndMissing(draft.keyPath)) {
            add(SettingsField::KeyPath,
                QObject::tr("There is no file at %1. The server would refuse to "
                            "start.")
                    .arg(draft.keyPath.trimmed()));
        }
    }

    return problems;
}

bool needsServerRestart(const SettingsDraft& before, const SettingsDraft& after)
{
    return before.port != after.port
           || before.useHttps != after.useHttps
           || before.certPath != after.certPath
           || before.keyPath != after.keyPath
           || before.tailscaleCertPath != after.tailscaleCertPath
           || before.tailscaleKeyPath != after.tailscaleKeyPath;
}

} // namespace core
