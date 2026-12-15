#pragma once

/**
 * @file MainWindow.h
 * @brief Declares the main application window for NestDrive.
 *
 * MainWindow is the central hub of the app. It owns:
 *  - The file browser UI (QTreeView + QFileSystemModel)
 *  - The server control bar (QPushButton + QLabel)
 *  - The FileServer instance (handles all HTTP file serving)
 *  - The DdnsUpdater instance (keeps DDNS hostname in sync with WAN IP)
 */

#include <QMainWindow>      // Base class for main application windows
                            // Provide the title bar, menu bar, and central widget area

#include <QTreeView>        // Widget that displays files in a tree structure
                            // We use this to show the E:/ drive contents as a file browser

#include <QFileSystemModel> // Provides live filesystem data to QTreeView
                            // It watches the directory and auto-refreshes when files changes

#include <QLabel>           // Displays static or dynamic text
                            // Used to show "Server Stopped" or the liver URL when running.

#include <QPushButton>      // Clickable button widget
                            // Used for the Start/Stop Server toggle button.

#include <QComboBox>        // Drop-down list widget
                            // Used to choose how the library is reached from outside.

#include <QLineEdit>        // Single-line text box
                            // Used read-only for the addresses, because unlike a label
                            // its width does not grow with its contents.

// —— Our Own Module Includes —————————————————————————————————————————————————————————————————

#include "core/FileServer/FileServer.h"     // HTTP file server — serves files over LAN/internet
                            // MainWindow creates and owns one instance of this.

#include "core/DdnsUpdater/DdnsUpdater.h"    // DDNS auto-updater — keeps hostname pointing to current IP
                            // to No-IP so nestdrive.ddns.net always resolves
                            // Only useful with a real public IP — see docs/REMOTE-ACCESS.md

#include "core/Tls/CertRenewer.h"   // Keeps a real certificate from expiring, without a restart
#include "core/Tls/Tailscale.h"     // Asks the local Tailscale node for its name and a certificate
#include "core/Tls/TlsConfig.h"     // resolveTlsPath(), so this reads the file the server serves

#include "core/Net/ConnectionCheck.h"   // Public address, or behind the provider's NAT?
#include "core/Net/ExternalReach.h"     // Can anything out there actually reach us?
#include "core/Net/ListenerProbe.h"     // Is anything actually listening on that address?
#include "core/Net/PublicAddress.h"     // What the internet sees us as, kept current
#include "core/Net/Upnp.h"              // Asks the router directly, and can forward a port
#include "core/Notify/LinkAnnouncement.h"   // Whether the link is worth emailing, and what to say
#include "core/Notify/SmtpClient.h"         // Sends it, since Qt has no SMTP client
#include "core/Remote/RemoteDiagnostics.h" // How far remote access got, and what stopped it
#include "core/Remote/RemoteMethod.h"   // Which of the two paths to use
#include "core/Settings/SafeMode.h"        // Starting cautiously after repeated crashes
#include "core/Settings/SettingsDraft.h"   // What the Settings dialog edits

#include <memory>
                            // MainWindow creates and owns one instance of this.

namespace db { class Database; }

#include "core/AppConfig/AppConfig.h"      // Reads credentials and settings from config.ini at runtime
                            // this is how we aviod hardcoding passwords in source code.
                            // config.ini lives at project root and is listed in .gitignore.

class MainWindow : public QMainWindow {
    // Q_OBJECT macro is mandatory for any Qt class that uses signals and slots.
    // It tells Qt's MOC (Meta-Object Compiler) to generate the signal/slot
    // connection plumbing for this class behind the scenes.
    Q_OBJECT

public:
    /**
     * @brief Constructs the main window, initializes all components,
     *        and builds the UI layout.
     * @param parent  Qt parent widget (nullptr = top-level window)
     */
    /**
     * @param database Used for the thumbnail index. May be null, in which case
     *                 thumbnails are disabled and the grid links originals.
     */
    explicit MainWindow(db::Database* database = nullptr, QWidget* parent = nullptr);

private slots:
    /**
     * @brief Toggles the HTTP file server on or off when button is clicked.
     * Connected to: m_serverBtn clicked signal
     */
    void onToggleServer();

    /**
     * @brief Updates UI to show green "Running at http://..." status.
     * Connected to: FileServer::serverStarted signal
     */
    void onServerStarted(QString ip, quint16 port);

    /**
     * @brief Resets UI back to grey "Server stopped" status.
     * Connected to: FileServer::serverStopped signal
     */
    void onServerStopped();

    /**
     * @brief Opens the account dialog.
     *
     * Also called once at startup when no account exists, which is the only time
     * the dialog refuses to be dismissed.
     */
    void onManageAccounts();

    /**
     * @brief Shows how to reach the library from outside the house.
     *
     * Reports what Tailscale is doing, the address to use, and the certificate's
     * expiry; explains the setup when there is nothing to report. Deliberately a
     * dialog rather than the start of a settings wizard — the roadmap's v0.5 wizard
     * does not exist, and remote access should not be the thing that invents it.
     */
    void onShowRemoteAccess();

    /** Saves the chosen remote-access method and re-runs setup for it. */
    void onRemoteMethodChanged(int index);

    /** Asks the router to forward the server's port to this machine. */
    void onForwardPort();

private:
    /**
     * @brief Shows what to type into a router that will not do it over UPnP.
     *
     * Names this machine's actual address rather than describing where to find it,
     * because that is the field people get wrong — a machine has several addresses
     * and only one of them is on the network. Offers to open the router's admin page
     * and to copy the address, so neither has to be transcribed by hand.
     */
    void showPortForwardingInstructions();

private slots:

    /**
     * @brief Chooses which folder is shared, and remembers it.
     *
     * The only way to change this used to be editing config.ini, whose default is
     * E:/ — a drive that exists on the machine this was written on and few others.
     */
    void onChooseFolder();

    /** Puts the shareable address on the clipboard. */
    void onCopyLink();

    /**
     * @brief Opens the Settings dialog and applies what comes back.
     *
     * The replacement for editing config.ini by hand, which on a packaged install
     * meant editing a file under Program Files or inside an .app bundle — so in
     * practice it meant the defaults were the only settings most installs had.
     */
    void onShowSettings();

    /**
     * @brief Opens the user guide, which is compiled into the binary.
     *
     * Modeless, so it can be left open on the port-forwarding section while the
     * Settings dialog is used beside it — which is how it is actually read.
     */
    void onShowGuide();

    /**
     * @brief Asks something on the internet to connect back, and reports what it hit.
     *
     * The one question this application cannot answer about itself. Everything else
     * it reports about remote access is inferred from inside the network, where a
     * correct address, a listening socket, a resolving hostname and a
     * correct-looking forwarding rule can all be true at once and the link still
     * dead.
     *
     * Confirms before sending, because the hostname goes to a third party.
     */
    void onCheckFromOutside();

private:
    /**
     * @brief Re-reads Tailscale's status and refreshes everything derived from it.
     *
     * One subprocess that answers in milliseconds, so it is safe on a button press.
     * Behind Re-check in both the Settings dialog and the Remote access dialog,
     * because the common case after fixing something — signing in, enabling MagicDNS
     * — is wanting to know whether it worked without restarting the application.
     */
    void refreshRemoteStatus();

    /** Everything core::diagnoseRemoteAccess() needs, gathered from live state. */
    core::RemoteFacts collectRemoteFacts() const;

    /** The current diagnosis. Cheap: no subprocess, just the stored facts. */
    core::RemoteDiagnosis currentDiagnosis() const;

    /**
     * @brief Brings the banner, the addresses and any open dialog up to date.
     *
     * Separate from refreshRemoteStatus() so that callers which have *just* queried
     * Tailscale do not query it again. Running the certificate check twice in a row
     * is harmless but makes the log read as though something is retrying.
     */
    void updateRemoteUi();

    /**
     * @brief Writes an accepted draft through to config.ini and the running server.
     *
     * Applies what can be applied live, and asks before restarting the server when a
     * change cannot take effect without it — a dialog that accepted a new port and
     * went on serving the old one would be worse than one that said so.
     */
    void applySettings(const core::SettingsDraft& before,
                       const core::SettingsDraft& after);

    /**
     * @brief Shows the Remote access dialog once.
     *
     * @return true when the owner pressed Re-check and wants it shown again. The
     *         caller loops on that rather than this function calling itself, which
     *         would leave each previous dialog alive with its own nested event loop.
     */
    bool showRemoteAccessOnce();

    /** Shows or hides the address rows and fills them in. */
    void refreshAddressBar();

    /**
     * @brief Emails the link, if there is one and it has changed.
     *
     * Safe to call as often as convenient, which is why it is called from both the
     * server starting and remote access settling rather than from one carefully
     * chosen place: the decision is core::planAnnouncement(), the de-duplication
     * lives in config.ini, and a call with nothing new to say does nothing and says
     * why in the log.
     */
    void announceLinkIfChanged();

    /**
     * @brief Reports a failed start: a short headline, and the reason in the banner.
     *
     * Split because the two have different constraints. The headline shares the
     * control bar, where a long string widens the window; the reason is another
     * component's message, often a sentence naming a path, and belongs somewhere
     * that wraps.
     */
    void reportStartFailure(const QString& headline, const QString& detail);

    /** Prompts for the administrator account when none exists yet. */
    void promptForFirstAdminIfNeeded();

    /**
     * @brief Logs and audits a newly created account. A no-op when none was.
     *
     * Shared by both entry points, because an account created from the Accounts
     * button is exactly as worth recording as the first one.
     */
    void recordAccountCreated(int userId, const QString& username);

    /**
     * @brief Works out how this machine is reachable, and prepares that path.
     *
     * Re-runnable: tears down whatever the last run built before starting again, so
     * changing the method in the control bar does not need a restart.
     *
     * Probing Tailscale is immediate, but classifying the connection is two network
     * round trips, so the second half finishes in applyRemoteMethod() once
     * core::ConnectionCheck reports. Nothing here blocks the window.
     */
    void setUpRemoteAccess();

    /**
     * @brief Does the work setUpRemoteAccess() defers.
     *
     * Only ever reached through the event loop, which is what makes destroying the
     * previous run's objects safe. Call setUpRemoteAccess() instead.
     */
    void rebuildRemoteAccess();

    /**
     * @brief Finishes setup once the connection type is known.
     *
     * Resolves the effective method, arranges certificate handling for it, and brings
     * the window's labels into line.
     */
    void applyRemoteMethod(core::ConnectionType connection);

    /**
     * @brief Starts the DDNS updater, if publishing an address is the right thing.
     *
     * Called from applyRemoteMethod() rather than the constructor, because the
     * decision needs the connection type: behind the provider's NAT the visible
     * address belongs to the provider and is shared, so publishing it would aim this
     * household's hostname at somebody else's connection.
     */
    void startDdnsIfUseful();

    /** Certificate renewal through Tailscale. Only for the Tailscale method. */
    void startTailscaleCertificates();

    /**
     * @brief Checks, but never replaces, the certificate for the public method.
     *
     * The distinction matters: on this path the certificate is the owner's, obtained
     * with win-acme or similar, and renewed by that tool's own scheduled task.
     * Overwriting it would undo their setup.
     */
    void checkPublicCertificate();

    /**
     * @brief The URL to reach this server from outside, or empty if there is none.
     *
     * Built from a name rather than an address wherever possible, because the
     * certificate is issued for the name — the MagicDNS name for the Tailscale
     * method, the DDNS hostname for the public one.
     */
    QString remoteUrl() const;

    /** "https" or "http", matching how the server was actually started. */
    QString scheme() const;

    /**
     * @brief The same server reached by bare address, or empty when there is none.
     *
     * `http://117.192.33.76:9090`. Public method only, always plain HTTP — no
     * certificate authority issues for a bare address, so an https link to one can
     * only ever be a browser warning.
     *
     * Offered beside remoteUrl() rather than instead of it because the two fail in
     * opposite circumstances: the hostname survives an address change but is useless
     * while a DDNS update is late or silently not happening, and this one always
     * reaches the house now but goes stale the moment the provider reassigns.
     */
    QString directUrl() const;

    /**
     * @brief The address worth sending to somebody, or empty when there is none.
     *
     * Prefers the remote address over the LAN one: a LAN address in a message works
     * only for people already in the house and fails confusingly for everyone else.
     */
    QString shareUrl() const;

    // ── UI Widget Members ──────────────────────────────────────────────────────
    // Initialized to nullptr so they have a safe default value before
    // setupUI() assigns real objects to them.
    
    void loadConfig(); // Helper method to load settings from config.ini — called once in constructor

    QTreeView*        m_fileTree   = nullptr; // The file browser tree — shows the shared folder
    QFileSystemModel* m_fileModel  = nullptr; // Supplies live filesystem data to m_fileTree
    QPushButton*      m_serverBtn  = nullptr; // "▶ Start Server" / "■ Stop Server" toggle button

    /**
     * @brief Short state only — "● Running", never an address.
     *
     * Addresses moved to m_localAddress and m_remoteAddress below, and that is the
     * whole of the fix for a window that grew wider than the screen. A QLabel's
     * width hint is the width of its text, so appending a MagicDNS name to this
     * label made the layout demand room for the whole string and the window obliged,
     * pushing its own controls off the right-hand edge.
     */
    QLabel*           m_serverStatus = nullptr;

    QLabel*           m_accountWarning = nullptr; // Shown while no account exists
    QLabel*           m_certWarning  = nullptr; // Shown while the certificate is near expiry
    QComboBox*        m_remoteMethodBox = nullptr; // Auto / Tailscale / Public link / LAN

    /**
     * @brief The two addresses, each in a line edit with its own Copy button.
     *
     * Read-only QLineEdits rather than labels for three reasons that all matter here:
     * their width hint does not depend on their contents, they scroll instead of
     * being elided, and their text can be selected and copied even by somebody who
     * does not notice the button.
     */
    QWidget*          m_localRow      = nullptr;
    QLineEdit*        m_localAddress  = nullptr;
    QWidget*          m_remoteRow     = nullptr;
    QLineEdit*        m_remoteAddress = nullptr;
    QLabel*           m_remoteCaption = nullptr;
    QPushButton*      m_copyRemoteBtn = nullptr;

    /// The bare-address link, shown on the public path only. See directUrl().
    QWidget*     m_directRow     = nullptr;
    QLineEdit*   m_directAddress = nullptr;
    QLabel*      m_directCaption = nullptr;
    QPushButton* m_copyDirectBtn = nullptr;

    /**
     * @brief The secondary controls, in a toolbar rather than the control bar.
     *
     * A QToolBar is the one container that handles not fitting: when the window is
     * too narrow for every button it moves the rest behind an overflow arrow instead
     * of forcing the window wider. Five buttons in a QHBoxLayout did the opposite,
     * and at 125% scaling on a 1366-wide laptop that was enough on its own to push
     * the window off the screen.
     */
    class QToolBar* m_toolBar        = nullptr;
    QAction*        m_accountsAction = nullptr;

    // ── Core Component Members ─────────────────────────────────────────────────
    // Both are heap-allocated with 'this' as Qt parent, so they are automatically
    // destroyed when MainWindow is destroyed — no manual delete needed.

    FileServer*   m_fileServer   = nullptr; // Owns the HTTP server lifecycle
    DdnsUpdater*  m_ddnsUpdater  = nullptr; // Owns the DDNS polling timer and API calls
    db::Database* m_database = nullptr;  // Not owned; outlives this window
    AppConfig     m_config;                // Loads settings from config.ini at startup

    // ── Remote access ──────────────────────────────────────────────────────────
    // unique_ptr rather than Qt parenting because core::Tailscale is not a QObject,
    // and the renewer has to be destroyed before it so its last call cannot outlive
    // what it calls into.
    std::unique_ptr<core::Tailscale>      m_tailscale;
    std::unique_ptr<core::CertRenewer>    m_certRenewer;
    std::unique_ptr<core::UpnpClient>     m_upnp;
    std::unique_ptr<core::ConnectionCheck> m_connectionCheck;

    /**
     * @brief Keeps the public address current, independently of DDNS.
     *
     * A Qt child rather than a unique_ptr, because unlike the three above it is never
     * rebuilt — it outlives every change of method and has no state tied to one.
     *
     * Exists because ConnectionCheck::start() emits finished() once and is never run
     * again, so its publicIp() is whatever was true when remote access was last set
     * up. That was good enough while the address only fed a diagnosis, and is not good
     * enough now that it feeds a link and an email.
     */
    core::PublicAddressWatcher* m_publicAddress = nullptr;
    std::unique_ptr<core::ListenerProbe>  m_probe;

    /**
     * Tests reachability from the internet. Like m_mail, it outlives any one run and
     * is not rebuilt by rebuildRemoteAccess(): nothing about it depends on which
     * remote method is in use.
     */
    std::unique_ptr<core::ExternalReachCheck> m_reachCheck;

    /**
     * Decided once, at the top of the constructor, from how the previous runs ended.
     * When active, this session uses Automatic remote access regardless of what is
     * configured — and config.ini is left exactly as the owner set it.
     */
    core::SafeModeDecision m_safeMode;

    /**
     * Sends the link by email. Outlives any one send, unlike the two above, because
     * nothing about it depends on the remote method — so it is not torn down and
     * rebuilt by rebuildRemoteAccess().
     */
    std::unique_ptr<core::SmtpClient>     m_mail;

    /// MagicDNS name from the last status query, empty when there is none.
    QString m_remoteName;

    /**
     * @brief The whole of the last `tailscale status --json` answer.
     *
     * Kept rather than reduced to the name, because the diagnosis needs the backend
     * state, whether MagicDNS is on, and how many peers are up — and querying again
     * at each point that wants one of those would run four subprocesses to answer one
     * question.
     */
    core::TailscaleStatus m_tailscaleStatus;

    /// The dialog currently open, so pushed-in status reaches it. Not owned.
    class SettingsDialog* m_settingsDialog = nullptr;

    /**
     * The user guide while it is open, or null. Held so a second press raises the
     * existing window instead of stacking identical copies; cleared on destroyed().
     */
    class HelpDialog* m_guide = nullptr;

    /// What detection concluded, and which path is actually in use.
    core::ConnectionType m_connection = core::ConnectionType::Unknown;
    core::RemoteMethod   m_method     = core::RemoteMethod::LanOnly;

    /// Why the effective method differs from what was configured, or empty.
    QString m_methodNote;

    /// True between setUpRemoteAccess() and the queued rebuild it asked for.
    bool m_remoteRebuildQueued = false;

    /**
     * @brief The last DDNS problem that a successful update could not reveal.
     *
     * Set from DdnsUpdater::hostnameMismatch. Held rather than only shown once,
     * because the Remote access dialog is where somebody goes to ask why the public
     * link does not work, and this is the answer.
     */
    QString m_ddnsNote;

    // ── Private Helper Method ──────────────────────────────────────────────────

    /**
     * @brief Builds and arranges all UI widgets inside the window.
     *
     * Kept separate from the constructor to keep the constructor clean and readable.
     * Called once at the very end of the constructor, after all members are initialized.
     *
     * Creates this layout structure:
     *   QMainWindow
     *   └── central QWidget
     *       └── QVBoxLayout  (vertical stack)
     *           ├── QHBoxLayout  (horizontal control bar)
     *           │   ├── m_serverBtn     (Start/Stop button)
     *           │   └── m_serverStatus  (URL or stopped label)
     *           └── m_fileTree  (file browser — fills remaining space)
     */
    void setupUI();
};
