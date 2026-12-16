#pragma once

#include <QString>
#include <QStringList>
#include <QSettings>

/**
 * @class AppConfig
 * @brief Reads and writes all application configuration.
 *
 * ### Where the file lives, and why it moved
 *
 * Up to v0.6 config.ini was read from the directory holding the executable, with the
 * working directory as a fallback. That worked during development and failed on every
 * real install:
 *
 *   - On Windows the installed location is `C:\Program Files\NestDrive`, which a
 *     standard account cannot write. Every save() silently failed, so a setting
 *     changed in the window was forgotten at the next launch — and the starter file
 *     was never written either, so there was nothing to hand-edit.
 *   - Inside a macOS `.app` bundle the directory is part of the signed payload.
 *     Writing there is a change to the application, not to its settings.
 *   - Inside a Linux AppImage the mount is read-only and disappears on exit.
 *
 * It now lives beside the database in the per-user data directory — see
 * app::paths::configFile() — which is writable on all three. Settings written in the
 * Settings dialog therefore persist, which is what makes editing the file by hand
 * unnecessary rather than merely discouraged.
 *
 * ### Migration
 *
 * A config.ini in either of the old locations is imported once, key by key, the first
 * time the new file is absent. Nothing is deleted and nothing is overwritten: if a
 * file already exists in the new location it wins outright, and the old one is logged
 * as ignored rather than merged, so there is never a question of which value is in
 * force. See importLegacyConfig().
 *
 * Credentials still live in this file and it is still never committed. On POSIX the
 * file is given owner-only permissions when written, since it now sits somewhere
 * predictable.
 *
 * Uses Qt's QSettings with IniFormat — a simple key=value file format.
 */
class AppConfig {
public:
    /**
     * @brief Opens the per-user config.ini, importing an older one if needed.
     *
     * Never fails: a missing or unwritable file leaves every getter on its documented
     * default, so the application starts and the window can report the problem.
     */
    explicit AppConfig();

    /**
     * @brief Opens a named file instead of the per-user one.
     *
     * For tests, which must not depend on the real profile of whoever runs them, and
     * for the import path below. Does no migration — the file named is the file used.
     */
    explicit AppConfig(const QString& filePath);

    /** The file actually in use. Worth logging; holds no secret by itself. */
    QString filePath() const { return m_settings.fileName(); }

    // ── DDNS Settings ──────────────────────────────────────────────
    QString ddnsUsername() const;  ///< No-IP account username, or a DDNS Key's
    QString ddnsPassword() const;  ///< No-IP account password, or a DDNS Key's

    /**
     * @brief The public hostname: the address that is shared and served.
     *
     * This is the name a browser is pointed at, the name the certificate has to
     * cover, and the name DNS must resolve to this machine. Something like
     * `nestdrive.ddns.net`.
     */
    QString ddnsHostname() const;

    /**
     * @brief What to name in the update request, when that is not the hostname.
     *
     * Empty normally, which means "update ddnsHostname()" — correct when the
     * credentials are a No-IP account login.
     *
     * It exists for No-IP's **DDNS Keys**, where the two are genuinely different
     * values and conflating them breaks everything quietly. A key is a credential
     * pair tied to a group of hostnames, and No-IP's documented client configuration
     * is to send the literal keyword `all.ddnskey.com` as the hostname — meaning
     * "every hostname this key covers" — while the address you actually share stays
     * the record you created.
     *
     * Before this key existed there was one field for both jobs, so entering what
     * No-IP's instructions tell you to enter produced working DDNS updates and a
     * published link pointing at `all.ddnskey.com`, which is No-IP's own domain. The
     * updates succeeded, the log was clean, and the link could never work.
     */
    QString ddnsUpdateHostname() const;

    // ── Server Settings ─────────────────────────────────────────────
    quint16 serverPort() const;    ///< HTTP server port (default: 9090)
    QString nasRoot()    const;    ///< Root directory to serve (default: E:/)

      // ── TLS (Step 1) ─────────────────────────────────────────────────────
    bool     useHttps()     const;   ///< true → start in HTTPS mode
    QString  certPath()     const;   ///< PEM certificate; leaf first, then any intermediates
    QString  keyPath()      const;   ///< PEM private key, EC or RSA, unencrypted

    // ── Remote access ────────────────────────────────────────────────────
    /**
     * @brief Whether to obtain and renew a certificate through Tailscale.
     *
     * Costs nothing when Tailscale is not installed or the node is logged out: the
     * server then keeps whatever certPath() points at, which for a LAN-only setup is
     * the self-signed pair from scripts/gen-cert.sh.
     *
     * Turn it off to manage the certificate by hand — a real public IP with
     * Let's Encrypt, for instance. See docs/REMOTE-ACCESS.md.
     */
    bool     useTailscaleCert() const;

    /**
     * @brief Where the certificate Tailscale issues is kept. NestDrive owns these.
     *
     * Separate from certPath() and keyPath() on purpose, and the separation is what
     * lets HTTPS be automatic on the Tailscale path.
     *
     * Those two belong to the owner: on a public IP they are obtained with win-acme
     * or similar, which installs its own renewal task. Writing a Tailscale
     * certificate over them would undo that setup, so for a long time the code
     * refused to request one at all unless useHttps was explicitly turned on — which
     * left every fresh install serving plain HTTP, because nobody edits an INI file
     * they have not been told about.
     *
     * With its own pair of files there is nothing to overwrite and nothing to ask.
     * A `.ts.net` certificate is only valid for a name Tailscale controls, so it can
     * never collide with the owner's own domain either.
     */
    QString  tailscaleCertPath() const;
    QString  tailscaleKeyPath()  const;

    /**
     * @brief Path to the tailscale binary, or empty to search the usual places.
     *
     * Empty is the normal setting, with the same contract as ffmpegPath(): beside
     * the application first, then PATH.
     */
    QString  tailscalePath() const;

    /**
     * @brief How many days before expiry to renew. Default 14.
     *
     * Values at or below zero fall back to the default rather than being taken
     * literally — see core::CertRenewer::shouldRenew(), where zero would otherwise
     * mean "renew only after it has already expired".
     */
    int      certRenewDays() const;

    /**
     * @brief Which remote-access path to use: auto, tailscale, public or lan.
     *
     * Parsed by core::remoteMethodFromString(). Anything unrecognised reads as auto.
     */
    QString  remoteMethod() const;
    void     setRemoteMethod(const QString& value);

    /**
     * @brief A remembered answer about this connection, used only as a fallback.
     *
     * Detection runs at every startup rather than trusting this, because the answer
     * is a property of the connection and not of the machine — a laptop moved between
     * two providers, one behind carrier-grade NAT and one not, would otherwise be told
     * something true about the wrong network. This is consulted only when detection
     * comes back Unknown, which happens when the router will not report its address
     * over UPnP and the public address does not settle the question by itself.
     *
     * Parsed by core::connectionTypeFromString().
     */
    QString  connectionType() const;
    void     setConnectionType(const QString& value);

    /**
     * @brief Whether NestDrive may ask the router to forward its port.
     *
     * Off by default. Creating a rule on somebody's router is a change to equipment
     * they own, made on their behalf, and it should follow a deliberate press rather
     * than happen because the capability was detected.
     */
    bool     upnpPortForward() const;

    // ── Media (Step 17) ──────────────────────────────────────────────────
    /**
     * @brief Path to an ffmpeg binary, or empty to search the usual places.
     *
     * Empty is the normal setting: media::FrameExtractor then looks beside the
     * application and on PATH. Set it only to point at a specific build — a
     * configured path that does not exist is reported and then ignored.
     */
    QString  ffmpegPath()   const;

    // ── Crash bookkeeping ────────────────────────────────────────────────
    /**
     * @brief Whether the previous run recorded an orderly exit.
     *
     * Written false early in startup and true on the way out, so a run that never
     * reaches the way out leaves it false. Defaults to **true** on a config file
     * that has never seen it, so a fresh install is not treated as having crashed.
     */
    bool cleanShutdown() const;
    void setCleanShutdown(bool value);

    /** Launches in a row that found no orderly exit recorded. See core::planSafeMode. */
    int  uncleanStartCount() const;
    void setUncleanStartCount(int value);

    /**
     * @brief Whether to record qDebug as well, which includes per-request detail.
     *
     * Off by default. This is the switch that makes an installed build able to say
     * more when something is being reproduced, and the reason the log is otherwise
     * nearly free: with it off, core::shouldRecord() drops every qDebug, so no amount
     * of HTTP traffic produces a line.
     *
     * Meant to be turned on, used, and turned off again. Nothing enforces that — a
     * 6 MiB ceiling is cheap enough that leaving it on is not a problem — but the
     * useful signal thins out considerably once every request is in there.
     */
    bool verboseDiagnostics() const;
    void setVerboseDiagnostics(bool value);

    /**
     * @brief Which service is asked to connect back, for the outside check.
     *
     * A URL template whose `%1` is replaced with the percent-encoded address to
     * fetch. Empty — the normal value — means use the built-in default, so that a
     * service which stops working can be replaced by an update rather than needing
     * every existing config file edited.
     *
     * Exists as a setting because this project has no server of its own to ask, so
     * the check necessarily depends on somebody else's, and the owner should be able
     * to substitute one they trust or run themselves.
     */
    QString reachServiceUrl() const;
    void    setReachServiceUrl(const QString& value);

    // ── Email notifications ──────────────────────────────────────────────
    /**
     * @brief Whether to email the link when it changes.
     *
     * Off by default and deliberately so. Sending needs the owner's own mail
     * credentials — there is no free service a published desktop binary can send
     * through, because an API key compiled into one is extracted and abused — so a
     * default of "on" could only produce failures.
     */
    bool emailNotifications() const;

    /// Where the link is sent. Usually the owner's own address.
    QString emailRecipient() const;

    QString smtpHost() const;
    quint16 smtpPort() const;      ///< Defaults to 587.

    /// `starttls`, `tls` or `none`. See core::smtp::Security.
    QString smtpSecurity() const;

    QString smtpUsername() const;
    QString smtpPassword() const;  ///< Never trimmed: app passwords may end in space.

    /// The From address. Falls back to smtpUsername() when not set separately.
    QString emailSender() const;

    /**
     * @brief The link and address last emailed, so a restart stays quiet.
     *
     * The de-duplication this feature lives or dies by: without it every launch
     * re-sends the same message, the owner starts ignoring them, and the one that
     * matters is ignored with them.
     */
    QString lastAnnouncedUrl() const;
    QString lastAnnouncedAddress() const;

    void setEmailNotifications(bool value);
    void setEmailRecipient(const QString& value);
    void setSmtpHost(const QString& value);
    void setSmtpPort(quint16 value);
    void setSmtpSecurity(const QString& value);
    void setSmtpUsername(const QString& value);
    void setSmtpPassword(const QString& value);
    void setEmailSender(const QString& value);

    /// Both at once: they are read together, so recording one alone re-announces.
    void setLastAnnounced(const QString& url, const QString& address);

    // ── Meta ─────────────────────────────────────────────────────────────
    /**
     * @brief Returns true if config.ini was found and loaded successfully.
     * Use this to show a warning in the UI if credentials are missing.
     */
    bool isLoaded() const;

    void setDdnsUsername(const QString& value);
    void setDdnsPassword(const QString& value);
    void setDdnsHostname(const QString& value);
    void setDdnsUpdateHostname(const QString& value);
    void setServerPort(quint16 value);
    void setNasRoot(const QString& value);
    void setUseHttps(bool value);
    void setCertPath(const QString& value);
    void setKeyPath(const QString& value);

    // Added in v0.7 so the Settings dialog can write every key it shows. A dialog
    // that can only save half of what it displays is worse than no dialog: the
    // fields that silently do not persist are indistinguishable from the ones that do.
    void setUseTailscaleCert(bool value);
    void setTailscaleCertPath(const QString& value);
    void setTailscaleKeyPath(const QString& value);
    void setTailscalePath(const QString& value);
    void setCertRenewDays(int value);
    void setUpnpPortForward(bool value);

    bool save();

    /**
     * @brief The per-user config.ini.
     *
     * app::paths::configFile() normally, falling back to the executable's directory
     * when no writable per-user location can be found at all — which would mean
     * QStandardPaths had nothing to offer, and a read-only path is still better than
     * an empty one.
     */
    static QString configPath();

    /**
     * @brief Locations earlier versions read config.ini from, most trusted first.
     *
     * The executable's directory, then the working directory — the same order
     * v0.5 and v0.6 searched in, so an existing install migrates the file it was
     * actually using rather than one that happens to be nearby.
     */
    static QStringList legacyConfigPaths();

    /**
     * @brief Copies every key from the first existing legacy file into @p target.
     *
     * Static and explicit about both ends so it can be tested without a user
     * profile. Does nothing when @p target already exists: the new location always
     * wins, and merging two files would leave no way to say which value is in force.
     *
     * @param importedFrom Set to the file that was read, when one was.
     * @return true when a file was imported.
     */
    static bool importLegacyConfig(const QString&     target,
                                   const QStringList& candidates,
                                   QString*           importedFrom = nullptr);

private:
    /**
     * @brief Writes a starter config.ini with every key at its default value.
     *
     * Only called when no config.ini exists. QSettings cannot preserve comments,
     * so writing on every construction would strip the annotations out of a
     * config the user had hand-edited from config.ini.example.
     */
    void writeStarterConfig();

    /**
     * @brief Carries values over from key names used by earlier versions.
     *
     * Must run before any getter and before writeStarterConfig(), otherwise a
     * default would be written first and the legacy value never consulted.
     */
    void migrateLegacyKeys();

    /**
     * @brief Restricts the file to its owner on POSIX. A no-op on Windows.
     *
     * The DDNS password is stored here in the clear, as it has to be: there is no
     * secure store on all three platforms that does not mean a new dependency, and
     * No-IP's update API needs the password itself rather than a token derived from
     * it. What can be done without one is to stop the file being world-readable,
     * which matters more now that it sits at a predictable per-user path instead of
     * wherever the build directory happened to be.
     */
    void restrictPermissions() const;

    QSettings m_settings; ///< Qt INI file reader
    bool      m_loaded;   ///< True if config.ini existed before this object opened it
};
