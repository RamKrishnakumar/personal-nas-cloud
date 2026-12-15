#include "AppConfig.h"

#include "app/Paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QDebug>

namespace {

/**
 * @brief The storage folder to offer when config.ini does not name one.
 *
 * Windows keeps "E:/" because that is the second drive this was built against and
 * changing it would move an existing user's library out from under them. Everywhere
 * else "E:/" is not a path at all, so suggesting it meant a Mac or Linux user's first
 * launch always showed the fallback with a warning about a drive that cannot exist.
 *
 * The home directory is the honest answer there: it exists, it is writable, and it is
 * somewhere the owner can recognise. MainWindow still falls back if even this is
 * missing, so this only changes which path is tried first.
 */
QString defaultNasRoot()
{
    const QString home = QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
    const QString fallback = home.isEmpty() ? QDir::rootPath() : home;

#ifdef Q_OS_WIN
    // Still E:/ where E:/ exists, so an existing library is not moved out from under
    // anyone. Where it does not, offering it was the one path guaranteed to be wrong:
    // the window fell back to the home directory anyway and logged a warning about a
    // drive letter the owner had never heard of.
    return QDir(QStringLiteral("E:/")).exists() ? QStringLiteral("E:/") : fallback;
#else
    return fallback;
#endif
}

} // namespace

QString AppConfig::configPath()
{
    const QString perUser = app::paths::configFile();
    if (!perUser.isEmpty())
        return perUser;

    // Only reachable when QStandardPaths can offer no writable location at all,
    // which in practice means a profile so broken that nothing else would work
    // either. Beside the executable is where v0.6 looked, so at least an existing
    // file is still found.
    qWarning() << "[Config] ⚠️ No writable per-user location; falling back to the "
                  "application directory.";
    return QCoreApplication::applicationDirPath() + QStringLiteral("/config.ini");
}

QStringList AppConfig::legacyConfigPaths()
{
    QStringList paths;

    const QString applicationDirectory = QCoreApplication::applicationDirPath();
    if (!applicationDirectory.isEmpty())
        paths << applicationDirectory + QStringLiteral("/config.ini");

    paths << QDir::currentPath() + QStringLiteral("/config.ini");

    // The working directory is the application directory for most launches, and
    // importing the same file twice would be harmless but confusing in the log.
    paths.removeDuplicates();
    return paths;
}

bool AppConfig::importLegacyConfig(const QString&     target,
                                   const QStringList& candidates,
                                   QString*           importedFrom)
{
    if (importedFrom)
        importedFrom->clear();

    if (target.isEmpty())
        return false;

    // The new location wins outright. Merging would mean a setting could be in force
    // from either file with nothing to say which, and that is a worse problem than a
    // stale file nobody reads.
    if (QFile::exists(target))
        return false;

    for (const QString& candidate : candidates) {
        if (candidate.isEmpty() || !QFile::exists(candidate))
            continue;

        if (QFileInfo(candidate).canonicalFilePath()
            == QFileInfo(target).absoluteFilePath()) {
            continue;                       // The same file; nothing to import.
        }

        QSettings source(candidate, QSettings::IniFormat);
        if (source.status() != QSettings::NoError) {
            qWarning() << "[Config] ⚠️ Could not read" << candidate
                       << "— status:" << source.status();
            continue;
        }

        // Copied key by key rather than by copying the file, so a legacy file with
        // keys this version no longer understands does not carry them forward, and so
        // the new file is written in the form QSettings produces.
        QSettings destination(target, QSettings::IniFormat);
        const QStringList keys = source.allKeys();
        for (const QString& key : keys)
            destination.setValue(key, source.value(key));

        destination.sync();

        if (destination.status() != QSettings::NoError) {
            qWarning() << "[Config] ❌ Could not write" << target
                       << "— status:" << destination.status();
            return false;
        }

        // Never the values. One of them is the DDNS password.
        qInfo() << "[Config] ✅ Imported" << keys.size() << "settings from"
                << candidate << "to" << target;

        if (importedFrom)
            *importedFrom = candidate;

        return true;
    }

    return false;
}

namespace {

/**
 * @brief The per-user path, with any legacy file imported into it first.
 *
 * The order matters, which is why this runs before the QSettings member is
 * constructed rather than in the constructor body: the getters each carry a default
 * and writeStarterConfig() writes all of them, so a starter file written first would
 * then be the "existing" file that blocks the import.
 */
QString preparedConfigPath()
{
    const QString target = AppConfig::configPath();
    const QStringList legacy = AppConfig::legacyConfigPaths();

    if (AppConfig::importLegacyConfig(target, legacy))
        return target;

    // Said out loud rather than passed over. Somebody who has been hand-editing a
    // file beside the executable needs to know that the one being read is now
    // somewhere else, or they go on editing a file nothing opens and conclude that
    // changing settings does not work.
    if (QFile::exists(target)) {
        for (const QString& path : legacy) {
            if (QFile::exists(path) && path != target) {
                qWarning() << "[Config] ⚠️ Ignoring" << path
                           << "— settings are read from" << target;
            }
        }
    }

    return target;
}

} // namespace

AppConfig::AppConfig()
    : AppConfig(preparedConfigPath())
{
}

AppConfig::AppConfig(const QString& filePath)
    : m_settings(filePath, QSettings::IniFormat)
    , m_loaded(QFile::exists(filePath))
{
    migrateLegacyKeys();

    if (!m_loaded) {
        qInfo() << "[Config] Writing a starter configuration at" << filePath;
        writeStarterConfig();
    }

    qInfo() << "[Config] Using" << filePath;
    restrictPermissions();
}

void AppConfig::restrictPermissions() const
{
#ifndef Q_OS_WIN
    const QString path = m_settings.fileName();
    if (!QFile::exists(path))
        return;

    QFile file(path);
    const QFile::Permissions wanted =
        QFile::ReadOwner | QFile::WriteOwner;

    if (file.permissions() != wanted && !file.setPermissions(wanted)) {
        // Not fatal, and not worth a warning banner: the file is inside the user's
        // own profile either way, and a filesystem that will not carry POSIX modes
        // (an exFAT home directory, say) is not a misconfiguration to report.
        qDebug() << "[Config] Could not restrict permissions on" << path;
    }
#endif
}

/**
 * @brief Moves values from key names used by earlier versions to current ones.
 *
 * v0.5's config.ini.example documented a [TLS] section:
 *
 *     [TLS]
 *     certificatePath=certs/server.crt
 *     privateKeyPath=certs/server.key
 *
 * but the code has always read Server/certPath and Server/keyPath. Anyone who
 * followed the example therefore had their cert paths silently ignored and fell
 * back to cert.pem / key.pem next to the executable.
 *
 * Carry the old values over so an existing config keeps working. A value already
 * present under the current key always wins. The legacy keys are left in place
 * rather than deleted — silently editing a user's config is worse than leaving a
 * stale key behind — but they are logged as ignored.
 */
void AppConfig::migrateLegacyKeys()
{
    struct Move { const char* legacy; const char* current; };
    static constexpr Move moves[] = {
        { "TLS/certificatePath", "Server/certPath" },
        { "TLS/privateKeyPath",  "Server/keyPath"  },
    };

    bool migrated = false;
    for (const Move& move : moves) {
        const QVariant legacyValue = m_settings.value(QLatin1String(move.legacy));
        if (legacyValue.isNull())
            continue;

        if (!m_settings.value(QLatin1String(move.current)).isNull()) {
            qDebug() << "[Config] ℹ️" << move.legacy << "ignored —"
                     << move.current << "is already set.";
            continue;
        }

        m_settings.setValue(QLatin1String(move.current), legacyValue);
        migrated = true;
        qDebug() << "[Config] ✅ Migrated" << move.legacy << "→" << move.current
                 << "=" << legacyValue.toString();
    }

    if (migrated)
        m_settings.sync();
}

/**
 * @brief Writes every key at its default value, creating config.ini.
 *
 * Only runs on first launch, when no config.ini exists. The getters below each
 * carry their own default, so this is not needed for reading — its purpose is
 * to leave the user a complete, editable file rather than an empty one.
 */
void AppConfig::writeStarterConfig()
{
    m_settings.setValue("Server/port",     9090);
    m_settings.setValue("Server/nasRoot",  defaultNasRoot());
    m_settings.setValue("Server/useHttps", false);
    m_settings.setValue("Server/certPath", "cert.pem");
    m_settings.setValue("Server/keyPath",  "key.pem");

    // Empty on purpose. The empty value means "look beside the application, then on
    // PATH", which is what should happen by default — writing a guess here would
    // instead produce a warning about a path that does not exist on most machines.
    m_settings.setValue("Media/ffmpegPath", "");

    m_settings.setValue("DDNS/username",   "");
    m_settings.setValue("DDNS/password",   "");
    m_settings.setValue("DDNS/hostname",   "");

    // Written out rather than left to the getters' defaults, so the file the owner
    // opens — or exports from the Settings dialog — shows the whole model rather than
    // the half of it that happens to have been set once.
    m_settings.setValue("Remote/method",            "auto");
    m_settings.setValue("Remote/connectionType",    "unknown");
    m_settings.setValue("Remote/useTailscaleCert",  true);
    m_settings.setValue("Remote/tailscaleCertPath", "tailscale-cert.pem");
    m_settings.setValue("Remote/tailscaleKeyPath",  "tailscale-key.pem");
    m_settings.setValue("Remote/tailscalePath",     "");
    m_settings.setValue("Remote/certRenewDays",     14);
    m_settings.setValue("Remote/upnpPortForward",   false);

    m_settings.sync();

    if (m_settings.status() != QSettings::NoError) {
        qWarning() << "[Config] ❌ Could not write" << m_settings.fileName()
                   << "— status:" << m_settings.status();
    }
}

// ── DDNS Getters ──────────────────────────────────────────────────────────────

QString AppConfig::ddnsUsername() const
{
    // "DDNS/username" reads the 'username' key under the [DDNS] section
    // The second argument is the default value if key is missing
    return m_settings.value("DDNS/username", "").toString();
}

QString AppConfig::ddnsPassword() const
{
    return m_settings.value("DDNS/password", "").toString();
}

QString AppConfig::ddnsHostname() const
{
    return m_settings.value("DDNS/hostname", "").toString();
}

QString AppConfig::ddnsUpdateHostname() const
{
    return m_settings.value("DDNS/updateHostname", "").toString().trimmed();
}

// ── Server Getters ────────────────────────────────────────────────────────────

quint16 AppConfig::serverPort() const
{
    // Returns 9090 as default if 'port' key is not found in config.ini
    return static_cast<quint16>(m_settings.value("Server/port", 9090).toInt());
}

QString AppConfig::nasRoot() const
{
    // Falls back to the platform's default when 'nasRoot' is absent — see
    // defaultNasRoot(), which is E:/ on Windows and the home directory elsewhere.
    return m_settings.value("Server/nasRoot", defaultNasRoot()).toString();
}


// ── TLS ───────────────────────────────────────────────────────────────────────
bool    AppConfig::useHttps()  const { return m_settings.value("Server/useHttps", false).toBool(); }
QString AppConfig::certPath()  const { return m_settings.value("Server/certPath", "cert.pem").toString(); }
QString AppConfig::keyPath()   const { return m_settings.value("Server/keyPath",  "key.pem").toString(); }
QString AppConfig::ffmpegPath() const { return m_settings.value("Media/ffmpegPath", "").toString().trimmed(); }

// ── Remote access ─────────────────────────────────────────────────────────────
// Defaults on. The feature is inert without Tailscale installed and logged in, so
// defaulting it off would mean every owner who did install Tailscale still had to
// find a setting before anything happened — and the whole point is that remote
// access stops needing configuration.
bool AppConfig::useTailscaleCert() const
{
    return m_settings.value("Remote/useTailscaleCert", true).toBool();
}

// Resolved against the executable's directory by core::resolveTlsPath(), the same as
// certPath() and keyPath(). Named distinctly from those so that a glance at the
// directory says which pair NestDrive maintains and which pair it must not touch.
QString AppConfig::tailscaleCertPath() const
{
    return m_settings.value("Remote/tailscaleCertPath",
                            "tailscale-cert.pem").toString();
}

QString AppConfig::tailscaleKeyPath() const
{
    return m_settings.value("Remote/tailscaleKeyPath",
                            "tailscale-key.pem").toString();
}

QString AppConfig::tailscalePath() const
{
    return m_settings.value("Remote/tailscalePath", "").toString().trimmed();
}

int AppConfig::certRenewDays() const
{
    return m_settings.value("Remote/certRenewDays", 14).toInt();
}

QString AppConfig::remoteMethod() const
{
    return m_settings.value("Remote/method", "auto").toString().trimmed();
}

void AppConfig::setRemoteMethod(const QString& value)
{
    m_settings.setValue("Remote/method", value);
}

QString AppConfig::connectionType() const
{
    return m_settings.value("Remote/connectionType", "unknown").toString().trimmed();
}

void AppConfig::setConnectionType(const QString& value)
{
    m_settings.setValue("Remote/connectionType", value);
}

bool AppConfig::upnpPortForward() const
{
    return m_settings.value("Remote/upnpPortForward", false).toBool();
}

bool AppConfig::cleanShutdown() const
{
    // True by default, so a config file that predates this — or a fresh install —
    // is not read as a crash. The alternative would greet every first launch after
    // an upgrade with a safe-mode notice.
    return m_settings.value("State/cleanShutdown", true).toBool();
}

void AppConfig::setCleanShutdown(bool value)
{
    m_settings.setValue("State/cleanShutdown", value);
}

int AppConfig::uncleanStartCount() const
{
    return m_settings.value("State/uncleanStarts", 0).toInt();
}

void AppConfig::setUncleanStartCount(int value)
{
    m_settings.setValue("State/uncleanStarts", qMax(0, value));
}

bool AppConfig::verboseDiagnostics() const
{
    // Off by default, and that default is what keeps the log cheap: with it off,
    // core::shouldRecord() drops every qDebug, which is where per-request logging
    // lives. See core::Logger for why that one decision removes the need for an
    // asynchronous writer.
    return m_settings.value("Diagnostics/verbose", false).toBool();
}

void AppConfig::setVerboseDiagnostics(bool value)
{
    m_settings.setValue("Diagnostics/verbose", value);
}

QString AppConfig::reachServiceUrl() const
{
    // Empty is the normal value, and means "whatever the build defaults to" — see
    // core::ExternalReachCheck::DefaultServiceTemplate. Storing the default here
    // instead would freeze today's choice into every config file ever written, so a
    // service that stopped working could not be replaced by an update.
    return m_settings.value("Remote/reachServiceUrl").toString().trimmed();
}

void AppConfig::setReachServiceUrl(const QString& value)
{
    m_settings.setValue("Remote/reachServiceUrl", value.trimmed());
}

// ── Email notifications ───────────────────────────────────────────────────────
//
// Off until asked for, and asked for explicitly. Mail cannot be sent without the
// owner's own credentials — see the note on SmtpAccount — so a default of "on" could
// only ever produce failures, and a default recipient does not exist.

bool AppConfig::emailNotifications() const
{
    return m_settings.value("Email/enabled", false).toBool();
}

QString AppConfig::emailRecipient() const
{
    return m_settings.value("Email/recipient").toString().trimmed();
}

QString AppConfig::smtpHost() const
{
    return m_settings.value("Email/smtpHost").toString().trimmed();
}

quint16 AppConfig::smtpPort() const
{
    // 587 with STARTTLS: what nearly every provider documents first today.
    const int port = m_settings.value("Email/smtpPort", 587).toInt();
    return (port > 0 && port <= 65535) ? quint16(port) : quint16(587);
}

QString AppConfig::smtpSecurity() const
{
    return m_settings.value("Email/security", QStringLiteral("starttls"))
        .toString()
        .trimmed();
}

QString AppConfig::smtpUsername() const
{
    return m_settings.value("Email/username").toString().trimmed();
}

QString AppConfig::smtpPassword() const
{
    // Not trimmed, unlike every other field here. An app password is generated rather
    // than chosen and may legitimately end in a space; silently removing it would
    // produce an authentication failure that no amount of re-typing would fix.
    return m_settings.value("Email/password").toString();
}

QString AppConfig::emailSender() const
{
    // Falls back to the username, which is the same address for an ordinary mailbox
    // and saves asking for it twice. It is separate because providers that allow
    // aliases refuse a From the authenticated account may not use.
    const QString sender = m_settings.value("Email/sender").toString().trimmed();
    return sender.isEmpty() ? smtpUsername() : sender;
}

// ── What has already been announced ───────────────────────────────────────────
//
// State rather than settings, and kept here because it has to outlive the process:
// its whole purpose is to stop a restart re-sending a link that has not changed.

QString AppConfig::lastAnnouncedUrl() const
{
    return m_settings.value("Email/lastAnnouncedUrl").toString();
}

QString AppConfig::lastAnnouncedAddress() const
{
    return m_settings.value("Email/lastAnnouncedAddress").toString();
}

void AppConfig::setEmailNotifications(bool value)
{
    m_settings.setValue("Email/enabled", value);
}

void AppConfig::setEmailRecipient(const QString& value)
{
    m_settings.setValue("Email/recipient", value.trimmed());
}

void AppConfig::setSmtpHost(const QString& value)
{
    m_settings.setValue("Email/smtpHost", value.trimmed());
}

void AppConfig::setSmtpPort(quint16 value)
{
    m_settings.setValue("Email/smtpPort", value);
}

void AppConfig::setSmtpSecurity(const QString& value)
{
    m_settings.setValue("Email/security", value.trimmed().toLower());
}

void AppConfig::setSmtpUsername(const QString& value)
{
    m_settings.setValue("Email/username", value.trimmed());
}

void AppConfig::setSmtpPassword(const QString& value)
{
    m_settings.setValue("Email/password", value);
}

void AppConfig::setEmailSender(const QString& value)
{
    m_settings.setValue("Email/sender", value.trimmed());
}

void AppConfig::setLastAnnounced(const QString& url, const QString& address)
{
    // Written together, because they are read together to decide whether anything
    // changed. Recording one without the other would announce the same news twice.
    m_settings.setValue("Email/lastAnnouncedUrl", url);
    m_settings.setValue("Email/lastAnnouncedAddress", address);
}

// ── Meta ──────────────────────────────────────────────────────────────────────
bool AppConfig::isLoaded() const
{
    return m_loaded;
}

void AppConfig::setDdnsUsername(const QString &value) { m_settings.setValue("DDNS/username", value); }

void AppConfig::setDdnsPassword(const QString &value) { m_settings.setValue("DDNS/password", value); }

void AppConfig::setDdnsHostname(const QString &value) { m_settings.setValue("DDNS/hostname", value); }

void AppConfig::setDdnsUpdateHostname(const QString& value)
{
    m_settings.setValue("DDNS/updateHostname", value.trimmed());
}

void AppConfig::setServerPort(quint16 value) { m_settings.setValue("Server/port", value); }

void AppConfig::setNasRoot(const QString &value) { m_settings.setValue("Server/nasRoot", value); }

void AppConfig::setUseHttps(bool value)               { m_settings.setValue("Server/useHttps",  value); }

void AppConfig::setCertPath(const QString& value)     { m_settings.setValue("Server/certPath",  value); }
void AppConfig::setKeyPath(const QString& value)      { m_settings.setValue("Server/keyPath",   value); }

void AppConfig::setUseTailscaleCert(bool value)
{
    m_settings.setValue("Remote/useTailscaleCert", value);
}

void AppConfig::setTailscaleCertPath(const QString& value)
{
    m_settings.setValue("Remote/tailscaleCertPath", value);
}

void AppConfig::setTailscaleKeyPath(const QString& value)
{
    m_settings.setValue("Remote/tailscaleKeyPath", value);
}

void AppConfig::setTailscalePath(const QString& value)
{
    m_settings.setValue("Remote/tailscalePath", value.trimmed());
}

void AppConfig::setCertRenewDays(int value)
{
    m_settings.setValue("Remote/certRenewDays", value);
}

void AppConfig::setUpnpPortForward(bool value)
{
    m_settings.setValue("Remote/upnpPortForward", value);
}

bool AppConfig::save()
{
    m_settings.sync();

    if (m_settings.status() != QSettings::NoError) {
        // Returned as well as logged. Up to v0.7 this failure was invisible on every
        // Windows install, because the file lived under Program Files and nothing
        // looked at the result — settings appeared to save and were gone at the next
        // launch. The Settings dialog now reports a false return to the user.
        qWarning() << "[Config] ❌ Could not save" << m_settings.fileName()
                   << "— status:" << m_settings.status();
        return false;
    }

    restrictPermissions();
    return true;
}