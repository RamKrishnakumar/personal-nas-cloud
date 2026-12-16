/**
 * @file MainWindow.cpp
 * @brief Main application window for NestDrive.
 *
 * This file is responsible for:
 *  1. Building the entire UI layout (server control bar + file browser)
 *  2. Owning and managing the FileServer instance (LAN/remote file access)
 *  3. Owning and managing the DdnsUpdater instance (keeps DDNS hostname current)
 *  4. Reacting to server start/stop events and updating UI labels accordingly
 */

// ── Includes ──────────────────────────────────────────────────────────────────
#include "MainWindow.h"                 // This file's own header — declares the class

#include <QVBoxLayout>                  // Vertical box layout — stacks widgets top to bottom
#include <QHBoxLayout>                  // Horizontal box layout — places widgets side by side
#include <QWidget>                      // Base class for all UI elements
#include <QHeaderView>                  // Controls the column header behaviour in QTreeView
#include <QDir>                         // Filesystem directory operations (checking if E:/ exists)
#include <QDebug>                       // qDebug() for logging to Qt Creator's output panel
#include <QDateTime>                    // Certificate expiry arithmetic
#include <QMessageBox>                  // Confirmation after an account is created
#include <QFile>                        // Is there a Tailscale certificate on disk yet?
#include <QFileDialog>                  // Choosing which folder to share
#include <QClipboard>                   // Copying the share link
#include <QGuiApplication>              // Reaching the clipboard
#include <QTimer>                       // Resetting the "Copied ✓" label
#include <QToolBar>                     // Secondary controls, with overflow when narrow
#include <QScreen>                      // Keeping the window inside the available area
#include <QStyle>                       // Standard icons for the toolbar actions
#include <QSignalBlocker>               // Setting the method box without re-entering
#include <QAbstractButton>              // Which button closed the Remote access dialog
#include <QDesktopServices>             // Opening the router's admin page
#include <QUrl>                         // ...which needs a URL to open

#include "app/Paths.h"
#include "auth/UserStore.h"             // Account lookup and creation
#include "db/AuditLog.h"                // Records account creation
#include "ui/AccountDialog.h"           // Collects a new account's details
#include "ui/SettingsDialog.h"          // Everything that used to need config.ini
#include "ui/HelpDialog.h"              // The user guide, compiled into the binary

#include "core/Diagnostics/Logger.h"    // Log detail, and the path for the viewer
#include "core/Tls/TlsSelection.h"      // Which certificate to start with

namespace {

/**
 * @brief One address row: a caption, a read-only field, and a Copy button.
 *
 * The caption is given a minimum width so the two rows line up, and the field is the
 * only thing that stretches. Returned as a widget rather than a layout so the whole
 * row can be hidden in one call — hiding a layout does not hide what is in it.
 */
QWidget* buildAddressRow(const QString& caption,
                         QLabel**       captionLabel,
                         QLineEdit**    field,
                         QPushButton**  copyButton,
                         QWidget*       parent)
{
    auto* row    = new QWidget(parent);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    *captionLabel = new QLabel(caption, row);
    (*captionLabel)->setMinimumWidth(110);

    *field = new QLineEdit(row);

    // Read-only rather than disabled. Disabled greys the text out, which reads as
    // unavailable; read-only keeps it legible, selectable and focusable, so the
    // address can be copied with the keyboard by somebody who never sees the button.
    (*field)->setReadOnly(true);
    (*field)->setCursorPosition(0);

    *copyButton = new QPushButton(QObject::tr("Copy"), row);
    (*copyButton)->setFixedHeight(28);

    layout->addWidget(*captionLabel);
    layout->addWidget(*field, 1);
    layout->addWidget(*copyButton);

    row->setVisible(false);
    return row;
}

/** Confirms a copy on the button itself, then puts its label back. */
void confirmCopy(QPushButton* button, const QString& text)
{
    QGuiApplication::clipboard()->setText(text);

    // On the button rather than in a dialog: a dialog for this needs dismissing,
    // which is more work than the copy saved.
    button->setText(QObject::tr("Copied ✓"));
    QTimer::singleShot(1500, button, [button] {
        button->setText(QObject::tr("Copy"));
    });
}

} // namespace

// ── Constructor ───────────────────────────────────────────────────────────────

/**
 * @brief Constructs the MainWindow.
 *
 * Order of operations:
 *  1. Initialize member objects (FileServer, DdnsUpdater) via initializer list
 *  2. Set window title and size
 *  3. Connect FileServer signals to our UI update slots
 *  4. Initialize and start the DdnsUpdater
 *  5. Build the UI layout (setupUI)
 *
 * @param parent  Qt parent widget — passing nullptr makes this a top-level window
 */
MainWindow::MainWindow(db::Database* database, QWidget* parent)
    : QMainWindow(parent)                    // Initialize Qt's base window class
    , m_database(database)                   // Not owned — created in main(), outlives this window
    , m_fileServer(new FileServer(this))     // Create file server — 'this' = Qt parent (auto memory managed)
    , m_ddnsUpdater(new DdnsUpdater(this))   // Create DDNS updater — 'this' = Qt parent (auto memory managed)
{
    // ── Log detail ────────────────────────────────────────────────────────────
    // main() starts the logger before this window exists, because everything between
    // the two can warn and those warnings are worth keeping. It starts at Normal,
    // since the owner's preference lives in config.ini and this is the first point at
    // which config.ini has been read. Nothing is lost by the ordering: the lines
    // before here are all qInfo or qWarning, which are recorded at either detail.
    core::Logger::instance().setDetail(m_config.verboseDiagnostics()
                                           ? core::LogDetail::Verbose
                                           : core::LogDetail::Normal);

    if (m_config.verboseDiagnostics())
        qInfo() << "[Log] Verbose diagnostics are on — every request will be recorded.";

    // ── Crash bookkeeping ─────────────────────────────────────────────────────
    // First, before anything that could itself crash, because the whole point is to
    // have recorded the attempt by the time it does.
    //
    // The flag is written false now and true on the way out, so a run that never
    // reaches the way out leaves it false and the next launch can tell. Two such in
    // a row set the configured remote method aside for one session — never in
    // config.ini, which stays as the owner left it. See core::planSafeMode().
    {
        const int unclean = m_config.cleanShutdown()
                                ? 0
                                : m_config.uncleanStartCount() + 1;

        m_safeMode = core::planSafeMode(
            unclean, core::remoteMethodFromString(m_config.remoteMethod()));

        qInfo().noquote() << "[Startup]" << m_safeMode.reason;

        m_config.setUncleanStartCount(unclean);
        m_config.setCleanShutdown(false);

        // Synced immediately. Left to the destructor it would never be written on
        // the one path that matters — the process ending abruptly — and the flag
        // would say "clean" after every crash.
        if (!m_config.save())
            qWarning() << "[Startup] Could not record this launch in" << m_config.filePath();
    }

    // Recorded as orderly on any exit that runs the event loop's shutdown, which
    // includes the tray's Quit and the window being closed. aboutToQuit rather than
    // the destructor: the destructor also runs on paths where the application is
    // being torn down after a fault, and marking those clean would defeat this.
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        m_config.setCleanShutdown(true);
        m_config.setUncleanStartCount(0);
        m_config.save();
    });

    // ── Window Setup ──────────────────────────────────────────────────────────
    // The version from the build rather than a literal. The title said "v0.5" for
    // the whole of v0.6 and v0.7, which is the kind of thing that makes somebody
    // reporting a bug give the wrong version number.
    setWindowTitle(tr("NestDrive %1").arg(QCoreApplication::applicationVersion()));

    // Clamped to what the screen actually offers. 900×650 is reasonable on a desktop
    // and larger than the usable area of a 1366×768 laptop at 125% scaling, where
    // the window opened with its own bottom edge under the taskbar.
    QSize preferred(900, 650);
    if (const QScreen* display = screen()) {
        const QSize available = display->availableGeometry().size() - QSize(80, 80);
        preferred = preferred.boundedTo(available.expandedTo(QSize(640, 440)));
    }
    resize(preferred);

    // Low enough that the window can be made genuinely narrow. Without it the
    // implicit minimum is whatever the widest child demands, which is how a long
    // address used to set a floor on the window's width.
    setMinimumSize(560, 360);

    // ── FileServer Signal Connections ─────────────────────────────────────────
    // Qt signals & slots: when FileServer emits a signal, our slot function
    // is called automatically. This keeps server logic decoupled from UI logic.

    // When server successfully starts → call onServerStarted() to update the UI label
    connect(m_fileServer, &FileServer::serverStarted,
            this,          &MainWindow::onServerStarted);

    // When server stops → call onServerStopped() to reset the UI label
    connect(m_fileServer, &FileServer::serverStopped,
            this,          &MainWindow::onServerStopped);

    // ── DDNS Updater Setup ────────────────────────────────────────────────────
    // Only the signal wiring here. Whether the updater actually runs is decided in
    // startDdnsIfUseful(), once the connection has been classified — publishing an
    // address is the wrong thing to do on a connection behind the provider's NAT.
    connect(m_ddnsUpdater, &DdnsUpdater::updateSucceeded,
            this, [](const QString& ip, const QString& response) {
        qDebug() << "[DDNS] ✅ Updated. IP:" << ip << "Response:" << response;
    });

    connect(m_ddnsUpdater, &DdnsUpdater::updateFailed,
            this, [](const QString& error) {
        qDebug() << "[DDNS] ❌ Failed:" << error;
    });

    // Kept rather than only logged, because this is the explanation for a public link
    // that cannot work and nothing else in the window can report it: as far as every
    // other signal is concerned the update succeeded.
    connect(m_ddnsUpdater, &DdnsUpdater::hostnameMismatch,
            this, [this](const QString& detail) {
        m_ddnsNote = detail;

        // Straight into the banner when this is the method in use. A public link
        // whose hostname points elsewhere is not a detail to find later.
        if (m_certWarning && m_method == core::RemoteMethod::Public) {
            m_certWarning->setTextFormat(Qt::PlainText);
            m_certWarning->setText(QStringLiteral("⚠️ %1").arg(detail));
            m_certWarning->setVisible(true);
        }
    });

    // The counterpart, and the reason it exists: without it the warning above stayed
    // for the rest of the session after the cause had gone. Somebody who went to
    // no-ip.com, fixed the hostname and came back saw exactly the same message, with
    // nothing to tell them whether they had succeeded.
    connect(m_ddnsUpdater, &DdnsUpdater::hostnameResolved, this,
            [this](const QString& hostname, const QString& address) {
        if (m_ddnsNote.isEmpty())
            return;

        m_ddnsNote.clear();
        qInfo().noquote() << "[DDNS] ✅" << hostname << "now resolves to" << address
                          << "— clearing the earlier warning.";

        // Rebuilt rather than merely hidden, so whatever the banner would ordinarily
        // be saying about this method comes back instead of a blank strip.
        updateRemoteUi();
    });

    // ── The address the internet sees ─────────────────────────────────────────
    // Separate from DdnsUpdater on purpose. Both ask ipify the same question, but
    // this one has to go on answering it for somebody who publishes their hostname
    // with No-IP's own client, or their router's DDNS, or not at all — and coupling
    // the two meant switching off NestDrive's updater also took away the bare-address
    // link and the "your address changed" email. See core::PublicAddressWatcher.
    m_publicAddress = new core::PublicAddressWatcher(this);

    connect(m_publicAddress, &core::PublicAddressWatcher::addressChanged, this,
            [this](const QString& address, const QString& previous) {
        if (previous.isEmpty())
            qInfo().noquote() << "[Address] The internet sees" << address;
        else
            qInfo().noquote() << "[Address] Changed from" << previous << "to" << address;

        // The row carries the new address, and then the email goes out. In that
        // order, so that a mail failure still leaves the window correct.
        updateRemoteUi();
        announceLinkIfChanged();
    });

    connect(m_publicAddress, &core::PublicAddressWatcher::lookupFailed, this,
            [](const QString& error) {
        // Warning, not error, and the row keeps its last value: a service that is
        // down is not evidence the household has lost its address, and blanking the
        // link on that basis would be wrong far more often than right.
        qWarning().noquote() << "[Address] ⚠️ Could not read the public address:"
                             << error;
    });

    // ── Thumbnails ────────────────────────────────────────────────────────────
    // Before the store, which is what passes the extractor on to the cache. Looks
    // beside the application and then on PATH when the config key is empty, which it
    // is by default.
    m_fileServer->setFrameExtractor(m_config.ffmpegPath());

    // The grid points at 320 px copies instead of originals, which is what makes a
    // folder of photos usable over a slow link.
    m_fileServer->setThumbnailStore(m_database, app::paths::thumbnailDirectory());

    // ── Optimised video ───────────────────────────────────────────────────────
    // Nothing is transcoded until someone tries to play a file: it costs roughly
    // four minutes of work per minute of 4K video on this class of machine, which is
    // not something to start uninvited.
    m_fileServer->setVideoStore(m_database, app::paths::videoDirectory());

    // ── Accounts ──────────────────────────────────────────────────────────────
    // Installs the gate, so from here nothing is served without a session. Also
    // builds the audit log, which is why this has to come before the first-run
    // prompt below: creating the administrator is itself an audited event.
    m_fileServer->setAccountStore(m_database);

    // ── Build UI ──────────────────────────────────────────────────────────────
    // Called last — all member objects must be initialized before UI is built
    // because setupUI() references m_fileServer and other members.
    setupUI();

    // ── Remote access ─────────────────────────────────────────────────────────
    // After setupUI() so the warning banner exists to report into, and before the
    // server can be started — which only happens on a button press, so this is in
    // time. Getting the order wrong the other way round means the very first
    // certificate request, the one most likely to fail because HTTPS has not been
    // enabled for the tailnet yet, reports into a label that does not exist and is
    // silently dropped.
    setUpRemoteAccess();

    // After the UI exists, so the dialog has a parent to be modal against.
    promptForFirstAdminIfNeeded();
}

// ── Accounts ──────────────────────────────────────────────────────────────────

void MainWindow::promptForFirstAdminIfNeeded()
{
    auth::UserStore* users = m_fileServer->accountStore();

    // Refreshes the warning banner as well, so it disappears the moment an account
    // exists rather than at the next launch.
    //
    // The wording changed in step 16 because step 14 inverted what zero accounts
    // means. It used to mean the library was open to anyone who could reach the port;
    // now the gate refuses every request, so it means nobody can get in at all —
    // including the owner. Leaving the old text up would have sent people looking for
    // an exposure that no longer exists while the real problem went unexplained.
    const auto refreshWarning = [this](int accounts) {
        const bool unusable = accounts == 0;
        m_accountWarning->setVisible(unusable);
        if (unusable) {
            m_accountWarning->setText(
                tr("⚠  No account exists yet, so nobody can sign in and no file can "
                   "be reached from another device — every request is sent to the "
                   "login page. Create an administrator account to start using "
                   "NestDrive."));
        }
    };

    if (!users) {
        m_accountsAction->setEnabled(false);
        m_accountsAction->setToolTip(tr("Unavailable: the database did not open."));
        refreshWarning(0);
        return;
    }

    if (users->count() > 0) {
        refreshWarning(users->count());
        return;
    }

    // Shown once, at first launch. Leaving without creating one is allowed but has to
    // be confirmed — the dialog explains that nothing is reachable until an account
    // exists — and the banner then stays up.
    AccountDialog dialog(users, /*firstAdmin=*/true, this);
    dialog.exec();

    refreshWarning(users->count());
    recordAccountCreated(dialog.createdUserId(), dialog.createdUsername());
}

void MainWindow::recordAccountCreated(int userId, const QString& username)
{
    if (username.isEmpty())
        return;                    // Nothing was created.

    qInfo() << "[Auth] Account created:" << username;

    // The one audited event that happens in this window rather than over HTTP. There
    // is no peer address because there is no request: it was done at the machine.
    if (db::AuditLog* audit = m_fileServer->auditLog())
        audit->recordUserCreate(userId, QStringLiteral("local"));
}

void MainWindow::onManageAccounts()
{
    auth::UserStore* users = m_fileServer->accountStore();
    if (!users)
        return;

    const bool firstAdmin = users->count() == 0;

    AccountDialog dialog(users, firstAdmin, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    m_accountWarning->setVisible(users->count() == 0);
    recordAccountCreated(dialog.createdUserId(), dialog.createdUsername());

    QMessageBox::information(
        this, tr("Account created"),
        tr("%1 can now sign in at %2/login.")
            .arg(dialog.createdUsername(),
                 m_fileServer->isRunning()
                     // scheme() rather than a literal "http": with HTTPS on, the
                     // address printed here was one the server would not answer on.
                     ? QStringLiteral("%1://%2:%3")
                           .arg(scheme(),
                                m_fileServer->localIP(),
                                QString::number(m_fileServer->port()))
                     : tr("the server address once it is running")));
}

// ── Remote access ─────────────────────────────────────────────────────────────
//
// Two paths out of the house, and they are not interchangeable.
//
// Tailscale works on any connection, including behind the provider's NAT, and needs
// no router configuration — but every viewing device has to have it installed. A
// forwarded port and the DDNS hostname give an ordinary link anyone can open with
// nothing installed, but need a connection whose router actually holds the address
// the internet sees.
//
// Which of those is true is measured rather than assumed. The owner here has one
// connection of each kind, and the usual shortcut of checking whether the public
// address falls in a reserved range gets one of them wrong.
//
// It has to be one or the other, not both: the two need certificates for different
// names, and Qt exposes no server-side SNI hook, so one listener can present exactly
// one certificate.

void MainWindow::setUpRemoteAccess()
{
    // ── Never rebuilt on the stack that asked for it ──────────────────────────
    //
    // This function destroys four objects, two of which have signals connected to
    // this window and outstanding network work. Destroying a QObject while one of
    // its signals is still being delivered corrupts the connection list that
    // QMetaObject::activate() is walking, and the process dies inside Qt with an
    // access violation that names nothing of ours:
    //
    //     Faulting module: Qt6Cored.dll   Exception code: 0xc0000005
    //     doActivate<0>(QObject*, int, void**)   qobject.cpp:4155
    //
    // The call sites make that hard to rule out by inspection: one is a combo box
    // signal, one is the Settings dialog closing, and the slow paths in between —
    // a blocking `tailscale cert`, a modal message box — are exactly the places an
    // event can be delivered while an emission is part-way through.
    //
    // Rather than audit every path for ever, the rebuild is moved off whatever stack
    // requested it and onto a clean one. Then there is no emission in progress to
    // corrupt, and the question stops needing an answer.
    //
    // Collapsing repeated requests into one is a second benefit: flicking through the
    // method selector used to run two subprocesses and a UPnP discovery per step.
    if (m_remoteRebuildQueued)
        return;

    m_remoteRebuildQueued = true;

    QMetaObject::invokeMethod(this, [this] {
        m_remoteRebuildQueued = false;
        rebuildRemoteAccess();
    }, Qt::QueuedConnection);
}

void MainWindow::rebuildRemoteAccess()
{
    // Torn down first, so this can be re-run when the method is changed in the
    // control bar without restarting the application.
    //
    // The two network objects are disconnected and handed to the event loop instead
    // of being deleted here. A reply may still be in flight, and destroying the
    // QNetworkAccessManager that owns it from under it is its own documented way to
    // crash; disconnecting first means the result of work we no longer care about
    // cannot reach a half-rebuilt window either.
    if (auto* oldCheck = m_connectionCheck.release()) {
        oldCheck->disconnect();
        oldCheck->deleteLater();
    }

    if (auto* oldUpnp = m_upnp.release()) {
        oldUpnp->disconnect();
        oldUpnp->deleteLater();
    }

    // These two are safe to drop here: the renewer is disconnected on the way out,
    // and core::Tailscale is not a QObject and has nothing connected to it. The
    // renewer goes first regardless, because it holds a raw pointer to the Tailscale
    // below it.
    if (m_certRenewer)
        m_certRenewer->disconnect();

    m_certRenewer.reset();
    m_tailscale.reset();

    m_remoteName.clear();
    m_methodNote.clear();
    m_tailscaleStatus = core::TailscaleStatus();
    m_method = core::RemoteMethod::LanOnly;

    if (m_certWarning)
        m_certWarning->setVisible(false);

    // Probed whatever the method, which is a change: this used to be gated on
    // useTailscaleCert, so turning the certificate off also turned off every piece
    // of information the window had about Tailscale — including the part that
    // explains why remote access is not working. The certificate setting now governs
    // only whether one is requested, which is what its name says.
    m_tailscale = std::make_unique<core::Tailscale>(m_config.tailscalePath());

    if (!m_tailscale->isAvailable()) {
        // Ordinary on a machine without it, and it has to stay ordinary: the LAN
        // keeps working. Debug rather than warning, for the same reason the DDNS
        // gate above is.
        qDebug() << "[Remote] ℹ️ Tailscale not found. See docs/REMOTE-ACCESS.md.";
        m_tailscale.reset();
    } else {
        qInfo() << "[Remote] Tailscale" << m_tailscale->versionLine()
                << "at" << m_tailscale->executable();

        m_tailscaleStatus = m_tailscale->status();
        m_remoteName      = m_tailscaleStatus.dnsName;

        if (m_tailscaleStatus.isOnline) {
            qInfo() << "[Remote] This machine is" << m_remoteName
                    << "at" << m_tailscaleStatus.address
                    << "| MagicDNS:" << (m_tailscaleStatus.magicDnsEnabled ? "on" : "off")
                    << "| peers online:" << m_tailscaleStatus.onlinePeerCount
                    << "of" << m_tailscaleStatus.peerCount;
        } else {
            qWarning().noquote()
                << "[Remote] ⚠️ Tailscale is installed but not ready — backend state"
                << (m_tailscaleStatus.backendState.isEmpty()
                        ? QStringLiteral("unknown")
                        : m_tailscaleStatus.backendState);
        }
    }

    // Classifying the connection is two network round trips, so it finishes in
    // applyRemoteMethod(). Blocking here would stall the window for the slower of
    // them at every launch.
    m_upnp = std::make_unique<core::UpnpClient>();

    // No Qt parent, deliberately. These are held in unique_ptr, and handing them
    // `this` as well would have both the parent and the smart pointer delete them.
    m_connectionCheck =
        std::make_unique<core::ConnectionCheck>(m_upnp.get());

    connect(m_connectionCheck.get(), &core::ConnectionCheck::finished,
            this, &MainWindow::applyRemoteMethod);

    m_connectionCheck->start();
}

void MainWindow::applyRemoteMethod(core::ConnectionType connection)
{
    m_connection = connection;

    // Detection runs every launch and is trusted over the stored answer, because the
    // answer belongs to the connection rather than to the machine — this laptop moves
    // between one provider behind carrier-grade NAT and one not. The stored value is
    // only a fallback for when the router will not say and the address alone does not
    // settle it.
    if (m_connection == core::ConnectionType::Unknown) {
        const core::ConnectionType remembered =
            core::connectionTypeFromString(m_config.connectionType());

        if (remembered != core::ConnectionType::Unknown) {
            m_connection = remembered;
            qInfo() << "[Remote] Detection was inconclusive; using the remembered "
                       "answer from config.ini.";
        }
    } else {
        // Worth storing for the next launch on a connection that cannot be
        // classified automatically.
        m_config.setConnectionType(core::connectionTypeToString(m_connection));
        m_config.save();
    }

    // Overridden for this run only when the last couple of launches did not end
    // cleanly. config.ini is untouched, which is the whole design: see
    // core::planSafeMode() for why resetting the stored method instead would be
    // worse than the crash it guards against.
    const core::RemoteMethod configured =
        m_safeMode.active ? core::RemoteMethod::Auto
                          : core::remoteMethodFromString(m_config.remoteMethod());

    const bool tailscaleOnline = m_tailscale && !m_remoteName.isEmpty();

    m_method = core::resolveRemoteMethod(configured,
                                         m_connection,
                                         tailscaleOnline,
                                         !m_config.ddnsHostname().isEmpty());

    // Said before the fallback note below, because it explains the fallback: with
    // safe mode on, `configured` is Automatic rather than what the owner chose, so
    // the usual "X was selected but is not available" wording would be describing a
    // substitution this made itself and blaming the connection for it.
    if (m_safeMode.active)
        m_methodNote = m_safeMode.notice;

    // Recorded when the result is not what was asked for. Falling back silently would
    // leave somebody who chose "Public link" with no idea why their link does not
    // work, which is the worst of both outcomes.
    if (!m_safeMode.active
        && configured != core::RemoteMethod::Auto && configured != m_method) {
        m_methodNote = tr("%1 was selected but is not available on this connection, "
                          "so %2 is in use.")
                           .arg(core::describeRemoteMethod(configured),
                                core::describeRemoteMethod(m_method));
        qWarning().noquote() << "[Remote] ⚠️" << m_methodNote;
    }

    qInfo().noquote() << "[Remote] Method:" << core::describeRemoteMethod(m_method);

    // Polled only on the public path, where the address is both visible outside and
    // liable to change. Started regardless of whether DDNS credentials are configured
    // — the address has to stay known to somebody who publishes their hostname by
    // other means, which includes anybody running No-IP's own client.
    if (m_method == core::RemoteMethod::Public)
        m_publicAddress->start();
    else
        m_publicAddress->stop();

    startDdnsIfUseful();

    switch (m_method) {
    case core::RemoteMethod::Tailscale:
        startTailscaleCertificates();
        break;

    case core::RemoteMethod::Public:
        checkPublicCertificate();
        break;

    case core::RemoteMethod::Auto:
    case core::RemoteMethod::LanOnly:
        break;
    }

    // Everything on screen was drawn before any of this was known: the status line
    // said "Running" with no address, and the banner had nothing in it.
    if (m_fileServer->isRunning())
        onServerStarted(m_fileServer->localIP(), m_fileServer->port());

    updateRemoteUi();
}

void MainWindow::startDdnsIfUseful()
{
    // Gate on the credentials themselves rather than on isLoaded(). A config.ini
    // written on first launch exists but has blank DDNS fields, and starting the
    // updater then would send a failing authentication request to No-IP every five
    // minutes — repeated failures can get an account blocked.
    const QString user = m_config.ddnsUsername();
    const QString pass = m_config.ddnsPassword();
    const QString host = m_config.ddnsHostname();

    if (user.isEmpty() || pass.isEmpty() || host.isEmpty()) {
        qDebug() << "[Main] ℹ️ DDNS credentials incomplete in"
                 << AppConfig::configPath()
                 << "— DDNS disabled. LAN access still works.";
        return;
    }

    if (m_connection == core::ConnectionType::CarrierNat) {
        // Deliberately refused, not merely skipped as pointless.
        //
        // Behind the provider's NAT the address an external service reports is the
        // provider's, shared with other subscribers. Publishing it would point this
        // household's hostname at somebody else's connection — so this is not a
        // wasted update, it is a wrong one.
        //
        // CarrierNat only, and the narrowness is the fix. DoubleNat used to land
        // here too, which stopped the updater on a connection where publishing was
        // both needed and correct: behind a second router of the owner's own the
        // visible address is still theirs. The hostname then went stale while they
        // worked from the inner network, and the public link was broken when they
        // returned to the outer one — a failure with no visible connection to its
        // cause. See core::ConnectionType::DoubleNat.
        qWarning() << "[DDNS] ⚠️ Not publishing: this connection is behind the "
                      "provider's NAT, so the visible address is not this "
                      "household's. See docs/REMOTE-ACCESS.md.";
        m_ddnsUpdater->stop();
        return;
    }

    if (m_connection == core::ConnectionType::DoubleNat) {
        // Published, and said out loud, because the two halves pull in different
        // directions here and somebody reading the log needs both: the address is
        // worth publishing, and the link still will not open until the outer router
        // forwards the port as well.
        qInfo() << "[DDNS] Publishing: the visible address is this household's own, "
                   "even though a second router sits in front of this one. A public "
                   "link also needs a forwarding rule on that outer router.";
    }

    // Two names, because for a No-IP DDNS Key they are different values: the update
    // request names `all.ddnskey.com` while the address shared stays the owner's own
    // hostname. Empty means there is no distinction, which is the account-login case.
    const QString updateHost = m_config.ddnsUpdateHostname();

    m_ddnsUpdater->setCredentials(user, pass,
                                  updateHost.isEmpty() ? host : updateHost,
                                  host);
    m_ddnsUpdater->start(5 * 60 * 1000);
}

void MainWindow::startTailscaleCertificates()
{
    // The one thing useTailscaleCert still governs: whether a certificate is
    // requested. Transport over the overlay works without one — Tailscale encrypts
    // it either way — so turning this off leaves remote access working over plain
    // HTTP rather than switching it off, which is what the setting means.
    if (!m_config.useTailscaleCert()) {
        qInfo() << "[Remote] Automatic certificates are switched off; serving the "
                   "tailnet over plain HTTP.";
        return;
    }

    // No useHttps check any more, and removing it is the point.
    //
    // This used to return early unless useHttps was explicitly set, on the reasoning
    // that certPath and keyPath are the owner's files and overwriting them would undo
    // a win-acme setup. The reasoning was sound; the conclusion was wrong. Since
    // useHttps defaults to false, every fresh install served plain http:// over its
    // .ts.net name — including, as it turned out, the first real one. A default that
    // can only be corrected by editing an INI file nobody has been told about is not
    // a default, it is a trap.
    //
    // The objection is answered by writing somewhere else entirely. The Tailscale
    // certificate now goes to its own pair of files, so there is nothing of the
    // owner's to overwrite and no reason left to ask first. See
    // AppConfig::tailscaleCertPath().
    m_certRenewer = std::make_unique<core::CertRenewer>(
        m_tailscale.get(),
        m_config.tailscaleCertPath(),
        m_config.tailscaleKeyPath());

    m_certRenewer->setDnsName(m_remoteName);
    m_certRenewer->setThresholdDays(m_config.certRenewDays());

    // Straight into the running server. This is the whole reason the renewer exists
    // as a signal rather than a function the start path calls once: a 90-day
    // certificate will come due while the server is up, and stopping it to install a
    // new one would interrupt whatever is being watched at the time.
    connect(m_certRenewer.get(), &core::CertRenewer::certificateRenewed,
            this, [this](const QSslConfiguration& configuration) {
        m_fileServer->reloadTls(configuration);

        if (m_certWarning)
            m_certWarning->setVisible(false);

        // A renewal of an already-HTTPS server needs nothing further: reloadTls()
        // affects connections made from here on, and the point of doing it this way
        // is that a 90-day certificate can come due without interrupting a download.
        if (m_fileServer->useHttps()) {
            qInfo() << "[Remote] ✅ Certificate installed without a restart.";

            // updateRemoteUi() and not refreshRemoteStatus(). This lambda runs inside
            // CertRenewer::certificateRenewed, and refreshRemoteStatus() calls
            // checkNow() on that same renewer — re-entering the object part-way
            // through its own emission, and starting a second `tailscale cert` on the
            // GUI thread for a certificate that has just this moment arrived.
            updateRemoteUi();
            return;
        }

        // Arriving while serving plain HTTP is the first-run case: the certificate did
        // not exist when the server was started, because this is the request that
        // created it. Switching scheme means re-listening — the scheme is fixed per
        // listener, and every URL already handed out has the wrong one in it.
        //
        // Restarted rather than left for the user to notice, because the alternative
        // is an application that is quietly less secure than it reports until somebody
        // happens to toggle it. Any transfer in flight is lost, which on the run that
        // obtains the very first certificate means nothing is lost.
        m_fileServer->setUseHttps(true);

        if (m_fileServer->isRunning()) {
            qInfo() << "[Remote] Certificate obtained — restarting on https://";
            m_fileServer->stop();

            if (!m_fileServer->start(m_config.serverPort())) {
                // Said rather than left to the serverStopped signal, which would
                // simply show "Server stopped" — and a server that stopped by itself
                // a minute after being started, for no stated reason, is the worst
                // thing this code could do.
                reportStartFailure(
                    tr("The server stopped while switching to HTTPS"),
                    m_fileServer->listenErrorString());
                return;
            }
        } else {
            qInfo() << "[Remote] ✅ Certificate obtained; the server will start on "
                       "https://";
        }

        // The URL's scheme has just changed, so every address on screen is now
        // wrong by one word.
        refreshAddressBar();
    });

    connect(m_certRenewer.get(), &core::CertRenewer::renewalFailed,
            this, [this](const QString& reason) {
        if (!m_certWarning)
            return;

        // The CLI's own words. The common cause is HTTPS certificates not being
        // enabled for the tailnet, and it names the admin page to fix it on.
        //
        // PlainText explicitly, because this string is another program's stderr:
        // under the default AutoText a stray angle bracket in it would be guessed at
        // as markup and swallow part of the message.
        m_certWarning->setTextFormat(Qt::PlainText);
        m_certWarning->setText(QStringLiteral("⚠️ Certificate renewal failed: %1")
                                   .arg(reason));
        m_certWarning->setVisible(true);
    });

    // Checks once now, then daily. The first call is what obtains a certificate on a
    // machine that has never had one — and the most likely one to fail, because
    // HTTPS certificates have to be enabled for the tailnet once before any request
    // can succeed. The renewalFailed handler above puts that in the banner.
    m_certRenewer->start();
}

void MainWindow::checkPublicCertificate()
{
    const QString hostname = m_config.ddnsHostname();

    // No longer gated on useHttps, and that gate was the bug. With HTTPS off this
    // function said nothing at all — so a library published to the whole internet
    // over plain HTTP, with its login form and password in clear text, drew no
    // comment anywhere in the window. The Tailscale path can be relaxed about
    // plaintext because the overlay encrypts it; this path has nothing underneath it.
    if (!m_config.useHttps()) {
        if (!m_certWarning)
            return;

        m_certWarning->setTextFormat(Qt::RichText);
        m_certWarning->setText(
            tr("⚠️ <b>%1</b> is served over plain HTTP, so anything sent to it "
               "across the internet — including the password used to sign in — can "
               "be read on the way. Obtain a certificate for that name and switch "
               "HTTPS on in Settings; see Remote access for the command.")
                .arg(hostname.isEmpty() ? tr("This link").toHtmlEscaped()
                                        : hostname.toHtmlEscaped()));
        m_certWarning->setVisible(true);
        return;
    }

    // Read, never written. On this path the certificate belongs to the owner: they
    // obtained it with win-acme or a similar tool, and that tool renews it on its own
    // schedule — which keeps working while NestDrive is closed, unlike anything this
    // process could arrange. Replacing it would quietly undo that.
    const QList<QSslCertificate> chain =
        QSslCertificate::fromPath(core::resolveTlsPath(m_config.certPath()),
                                  QSsl::Pem);

    const QSslCertificate leaf = chain.isEmpty() ? QSslCertificate() : chain.first();

    if (!m_certWarning)
        return;

    m_certWarning->setTextFormat(Qt::RichText);

    if (!core::CertRenewer::covers(leaf, hostname)) {
        // Exactly the failure a phone found on the other path: a certificate that is
        // perfectly valid but for the wrong name. Said here, in the window, rather
        // than left for somebody to discover on a device they have already handed to
        // a relative.
        m_certWarning->setText(
            tr("⚠️ The certificate does not cover <b>%1</b>, so browsers will warn "
               "about it. Obtain one for that name — see Remote access for the "
               "command — and point certPath and keyPath at it.")
                .arg(hostname.toHtmlEscaped()));
        m_certWarning->setVisible(true);
        return;
    }

    if (core::CertRenewer::shouldRenew(leaf.expiryDate(),
                                       QDateTime::currentDateTimeUtc(),
                                       m_config.certRenewDays())) {
        m_certWarning->setText(
            tr("⚠️ The certificate for <b>%1</b> expires on %2, and NestDrive does "
               "not manage this one. Renew it with the tool that issued it.")
                .arg(hostname.toHtmlEscaped(),
                     leaf.expiryDate().toString(QStringLiteral("d MMMM yyyy"))));
        m_certWarning->setVisible(true);
    }
}

// ── Diagnosis ─────────────────────────────────────────────────────────────────

core::RemoteFacts MainWindow::collectRemoteFacts() const
{
    core::RemoteFacts facts;

    facts.wantTailscale = m_method == core::RemoteMethod::Tailscale;
    facts.cliFound      = m_tailscale && m_tailscale->isAvailable();
    facts.status        = m_tailscaleStatus;

    // Read from the configured path rather than through the renewer, because the
    // renewer does not exist when automatic certificates are switched off — and in
    // that state there may still be a perfectly good certificate on disk from before
    // it was turned off. Asking the renewer would have reported "no certificate" for
    // a server that was serving one.
    //
    // Through core::resolveTlsPath() either way, so the window cannot report on a
    // different file from the one the server loads.
    const QList<QSslCertificate> chain = QSslCertificate::fromPath(
        core::resolveTlsPath(m_config.tailscaleCertPath()), QSsl::Pem);

    const QSslCertificate leaf = chain.isEmpty() ? QSslCertificate() : chain.first();

    facts.certificateOnDisk     = !leaf.isNull();
    facts.certificateCoversName = core::CertRenewer::covers(leaf, m_remoteName);

    facts.certificateExpiringSoon =
        facts.certificateOnDisk
        && core::CertRenewer::shouldRenew(leaf.expiryDate(),
                                          QDateTime::currentDateTimeUtc(),
                                          m_config.certRenewDays());

    facts.serverListening = m_fileServer->isRunning();

    return facts;
}

core::RemoteDiagnosis MainWindow::currentDiagnosis() const
{
    return core::diagnoseRemoteAccess(collectRemoteFacts());
}

void MainWindow::refreshRemoteStatus()
{
    // A wait cursor, because the second half of this can genuinely take a while.
    // The status query is local and answers in milliseconds, but checkNow() may
    // decide a certificate is due, and `tailscale cert` then talks to Let's Encrypt
    // and waits for a DNS-01 challenge to be seen — core::Tailscale allows it 90
    // seconds. It runs on this thread, so the window stops repainting; saying so
    // with the cursor is the least that is owed.
    //
    // Not moved to a thread here. The call is already made this way during startup,
    // moving it would mean making core::Tailscale and core::CertRenewer safe to use
    // from another thread, and the only time it is slow is the time the owner pressed
    // the button in order to make it happen.
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);

    if (m_tailscale && m_tailscale->isAvailable()) {
        m_tailscaleStatus = m_tailscale->status();
        m_remoteName      = m_tailscaleStatus.dnsName;
    }

    // Asked to try again as well as asked what it sees. Somebody pressing Re-check
    // after enabling HTTPS for their tailnet wants the certificate requested now,
    // not at the next daily tick — and that request is the whole point of the press.
    // checkNow() returns immediately when there is nothing due, so the slow path is
    // only ever taken when something was actually wrong.
    if (m_certRenewer) {
        m_certRenewer->setDnsName(m_remoteName);
        m_certRenewer->checkNow();
    }

    QGuiApplication::restoreOverrideCursor();

    updateRemoteUi();
}

void MainWindow::updateRemoteUi()
{
    refreshAddressBar();

    // Here rather than at the moment the server starts, and that choice matters. At
    // start() the remote method is often still being worked out — a UPnP round trip
    // and a `tailscale status` away — so remoteUrl() is frequently empty for a second
    // or two afterwards. This function runs every time that picture settles, which is
    // exactly when there is something true to say.
    //
    // Calling it more often than necessary is deliberately harmless: the decision is
    // pure and the de-duplication is in config.ini, so a call with no news does
    // nothing.
    announceLinkIfChanged();

    const core::RemoteDiagnosis diagnosis = currentDiagnosis();
    qInfo().noquote() << "[Remote] Stage:" << core::remoteStageName(diagnosis.stage)
                      << "—" << diagnosis.headline;

    // Logged at warning level, individually. These are the node's own words about
    // something that is wrong with it, and the most useful of them — "failed to set
    // the DNS configuration of your device" — explains a symptom nothing in
    // NestDrive's own logs could account for.
    for (const QString& warning : diagnosis.warnings)
        qWarning().noquote() << "[Remote] ⚠️ Tailscale:" << warning;

    // The banner is shared with checkPublicCertificate(), which owns it on the public
    // path — so this writes to it only on the path it is about. Without that guard
    // the public certificate warning was set and then overwritten a few lines later
    // by a Tailscale diagnosis that did not apply, which is how a wrong-name
    // certificate on a public link would have become invisible.
    if (m_certWarning && m_method == core::RemoteMethod::Tailscale) {
        QStringList lines;

        // Only what blocks remote access, and not everything that does. Two
        // exclusions, both because a banner nobody needs is a banner nobody reads:
        //
        //   - A missing certificate, which does not stop anything working and is
        //     being dealt with automatically. Reported in the dialogs instead.
        //   - The server not running, which the owner can see from the button two
        //     inches away and which is the state every launch starts in. Warning
        //     about it meant a fresh start always opened with an orange banner
        //     saying "press the button you have not pressed yet".
        const bool worthABanner =
            diagnosis.blocking && diagnosis.stage != core::RemoteStage::ServerStopped;

        if (worthABanner) {
            lines << (diagnosis.nextStep.isEmpty()
                          ? QStringLiteral("⚠️ %1").arg(diagnosis.headline)
                          : QStringLiteral("⚠️ %1 — %2")
                                .arg(diagnosis.headline, diagnosis.nextStep));
        }

        // And Tailscale's own complaints, whatever the stage — including Ready, where
        // "failed to set the DNS configuration of your device" is the only thing on
        // screen that can explain a link nobody else can open.
        for (const QString& warning : diagnosis.warnings)
            lines << QStringLiteral("⚠️ Tailscale: %1").arg(warning);

        m_certWarning->setTextFormat(Qt::PlainText);
        m_certWarning->setText(lines.join(QLatin1Char('\n')));
        m_certWarning->setVisible(!lines.isEmpty());
    } else if (m_certWarning && m_method == core::RemoteMethod::LanOnly) {
        // Nothing about the tailnet is worth a banner on a setup that is not using
        // it, even when Tailscale is installed and unhappy.
        m_certWarning->setVisible(false);
    }

    if (m_settingsDialog) {
        m_settingsDialog->setRemoteStatus(diagnosis, remoteUrl());
        m_settingsDialog->setMethodInUse(core::describeRemoteMethod(m_method),
                                         m_methodNote);
        m_settingsDialog->setTailscaleInfo(
            m_tailscale ? m_tailscale->executable() : QString(),
            m_tailscale ? m_tailscale->versionLine() : QString());
    }
}

QString MainWindow::scheme() const
{
    return m_fileServer->useHttps() ? QStringLiteral("https") : QStringLiteral("http");
}

QString MainWindow::remoteUrl() const
{
    QString host;

    switch (m_method) {
    case core::RemoteMethod::Public:
        host = m_config.ddnsHostname();
        break;

    case core::RemoteMethod::Tailscale:
        // The name ahead of the address. The certificate is issued for the name, so
        // reaching the server by address produces exactly the warning a real
        // certificate exists to remove.
        host = !m_remoteName.isEmpty() ? m_remoteName : m_fileServer->overlayIP();
        break;

    case core::RemoteMethod::Auto:
    case core::RemoteMethod::LanOnly:
        break;
    }

    if (host.isEmpty())
        return {};

    return QStringLiteral("%1://%2:%3")
        .arg(scheme(), host, QString::number(m_fileServer->port()));
}

QString MainWindow::directUrl() const
{
    // Public only. On the overlay the address is Tailscale's and already in the link;
    // on local-network-only there is deliberately nothing reachable from outside.
    if (m_method != core::RemoteMethod::Public)
        return {};

    // The watcher rather than m_connectionCheck, and that distinction is the point of
    // it: ConnectionCheck::start() emits finished() once and is never run again, so
    // its address is whatever was true when remote access was last set up. An address
    // that silently stopped being current is worse than no address, because it is
    // offered as a link.
    return core::directAddressUrl(m_publicAddress->address(),
                                  m_fileServer->port());
}

QString MainWindow::shareUrl() const
{
    // The remote address when there is one, because that is the link worth sending:
    // a LAN address pasted into a message works only for whoever is already in the
    // house, and fails confusingly for everyone else.
    const QString remote = remoteUrl();
    if (!remote.isEmpty())
        return remote;

    const QString local = m_fileServer->localIP();
    if (local.isEmpty())
        return {};

    return QStringLiteral("%1://%2:%3")
        .arg(scheme(), local, QString::number(m_fileServer->port()));
}

void MainWindow::onCopyLink()
{
    const QString url = shareUrl();
    if (url.isEmpty())
        return;

    confirmCopy(m_copyRemoteBtn, url);
    qInfo() << "[UI] Copied" << url << "to the clipboard.";
}

void MainWindow::announceLinkIfChanged()
{
    // Gathered rather than decided here. The decision is core::planAnnouncement(),
    // which is pure and tested — including the three cases that prompted this: a
    // changed public address behind an unchanged name, a tailnet link, and silence
    // on local-network-only.
    core::AnnouncementInputs inputs;
    inputs.enabled   = m_config.emailNotifications();
    inputs.recipient = m_config.emailRecipient();
    inputs.method    = m_method;

    // remoteUrl(), never shareUrl(). shareUrl() falls back to the address on this
    // network, which is right for the clipboard and wrong for an email: a 192.168.x
    // link mailed to somebody is unreachable from the one place email implies they
    // are. It is also what makes local-network-only send nothing without a branch.
    inputs.url = remoteUrl();

    // The watcher, falling back to the one-shot check. The watcher polls, so it is
    // the only one of the two that can still be right an hour after startup — and
    // being told when this changes is the entire point of the feature.
    inputs.publicAddress = !m_publicAddress->address().isEmpty()
                               ? m_publicAddress->address()
                               : (m_connectionCheck ? m_connectionCheck->publicIp()
                                                    : QString());

    inputs.directUrl = directUrl();

    inputs.lastAnnouncedUrl     = m_config.lastAnnouncedUrl();
    inputs.lastAnnouncedAddress = m_config.lastAnnouncedAddress();
    inputs.serverRunning        = m_fileServer->isRunning();
    inputs.usesHttps            = m_fileServer->useHttps();

    const core::Announcement planned = core::planAnnouncement(inputs);

    if (!planned.send) {
        // Debug rather than info: most calls land here, and every one of them is an
        // ordinary state rather than a problem. The reason is kept because "no email
        // arrived" otherwise has six indistinguishable causes.
        qDebug().noquote() << "[Mail] Not sending —" << planned.reason;
        return;
    }

    if (!m_mail)
        m_mail = std::make_unique<core::SmtpClient>();

    if (m_mail->isBusy()) {
        // Not queued, and nothing is lost by dropping it: the link is still
        // unannounced, so the next call reaches the same conclusion and sends it.
        qDebug() << "[Mail] A message is already going out; will retry later.";
        return;
    }

    core::SmtpAccount account;
    account.host        = m_config.smtpHost();
    account.port        = m_config.smtpPort();
    account.security    = core::smtp::securityFromString(m_config.smtpSecurity());
    account.username    = m_config.smtpUsername();
    account.password    = m_config.smtpPassword();
    account.fromAddress = m_config.emailSender();

    // Replaced rather than added to. One send is in flight at a time, so a stale
    // handler from the previous one would only record the wrong link against the
    // wrong result.
    QObject::disconnect(m_mail.get(), nullptr, this, nullptr);

    const QString announcedUrl     = inputs.url;
    const QString announcedAddress = inputs.publicAddress;

    connect(m_mail.get(), &core::SmtpClient::finished, this,
            [this, announcedUrl, announcedAddress](bool ok, const QString& detail) {
        if (!ok) {
            // Deliberately not recorded on failure, so the next opportunity tries
            // again. Recording regardless would mean one bad password silently costs
            // the owner every future notification about this link.
            qWarning().noquote() << "[Mail] ⚠️ Could not send the link:" << detail;
            return;
        }

        m_config.setLastAnnounced(announcedUrl, announcedAddress);

        // Synced now rather than at exit. This application is routinely ended
        // abruptly — the Windows installer force-closes it — and losing this record
        // means the same link is announced again on the next launch.
        if (!m_config.save())
            qWarning() << "[Mail] Sent, but could not record it in" << m_config.filePath();
    });

    qInfo().noquote() << "[Mail] Sending the link to" << inputs.recipient
                      << "—" << planned.reason;

    m_mail->send(account, inputs.recipient, planned.subject, planned.body);
}

void MainWindow::onChooseFolder()
{
    const QString current = m_config.nasRoot();

    const QString chosen = QFileDialog::getExistingDirectory(
        this, tr("Choose the folder to share"),
        QDir(current).exists() ? current : QDir::homePath(),
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

    if (chosen.isEmpty())
        return;                     // Cancelled.

    // Written through AppConfig so it survives a restart. Without this the choice
    // would last exactly as long as the window.
    m_config.setNasRoot(chosen);
    m_fileServer->setNasRoot(chosen);

    // Synced now rather than left to QSettings' destructor. The destructor only runs
    // on an orderly exit, and this application is routinely ended otherwise: the
    // Windows installer force-closes it to replace the executable. A choice made in
    // this dialog and then lost to an upgrade would look like the dialog not working.
    if (!m_config.save()) {
        QMessageBox::warning(
            this, tr("Settings not saved"),
            tr("NestDrive is now sharing %1, but could not record the choice in:\n\n"
               "%2\n\nIt will be forgotten when NestDrive closes.")
                .arg(chosen, m_config.filePath()));
    }

    // The tree is rooted at the old folder, so it has to be re-pointed as well or the
    // window goes on showing somewhere the server is no longer serving.
    if (m_fileModel && m_fileTree) {
        m_fileModel->setRootPath(chosen);
        m_fileTree->setRootIndex(m_fileModel->index(chosen));
    }

    qInfo() << "[UI] Sharing" << chosen;

    // DontResolveSymlinks above keeps the path as the owner picked it; FileRouter
    // canonicalises it internally for containment checks and knows how to strip
    // either form — see http::stripRoot().
    if (m_fileServer->isRunning()) {
        m_serverStatus->setToolTip(
            tr("Now sharing %1. Already-open pages may need a refresh.").arg(chosen));
    }
}

// ── Settings ──────────────────────────────────────────────────────────────────

void MainWindow::onCheckFromOutside()
{
    const QString host = m_config.ddnsHostname().trimmed().isEmpty()
                             ? (m_connectionCheck ? m_connectionCheck->publicIp()
                                                  : QString())
                             : m_config.ddnsHostname().trimmed();

    if (host.isEmpty()) {
        QMessageBox::information(
            this, tr("Check from outside"),
            tr("There is no public address to test yet. Set a hostname in Settings, "
               "or wait for the connection check to report this home's address."));
        return;
    }

    // Asked before anything is sent, because this is the only feature here that
    // tells a third party anything at all. The hostname is the thing being asked
    // about so it cannot be withheld, and saying exactly what leaves and what does
    // not is better than a vaguer warning that gets clicked through.
    const auto answer = QMessageBox::question(
        this, tr("Check from outside"),
        tr("<p>This asks a service on the internet to open "
           "<tt>http://%1:%2/</tt> and reports what happened — whether the "
           "connection was refused, ignored, or answered.</p>"
           "<p>It is the only question that cannot be answered from this computer: "
           "everything else NestDrive reports is worked out from inside your own "
           "network.</p>"
           "<p><b>%1 is sent to that service.</b> Your password is not, and neither "
           "is anything from your library.</p>")
            .arg(host, QString::number(m_fileServer->port())),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);

    if (answer != QMessageBox::Yes)
        return;

    if (!m_reachCheck) {
        m_reachCheck = std::make_unique<core::ExternalReachCheck>();

        connect(m_reachCheck.get(), &core::ExternalReachCheck::finished, this,
                [this](const core::ReachResult& result) {
            QString body = tr("<p><b>%1</b></p><p>%2</p>")
                               .arg(result.headline, result.detail);

            if (!result.nextStep.isEmpty())
                body += tr("<p><b>What to try:</b> %1</p>").arg(result.nextStep);

            QMessageBox report(this);
            report.setWindowTitle(tr("Check from outside"));
            report.setTextFormat(Qt::RichText);
            report.setText(body);

            // Informational for a working link, a warning otherwise. The icon is the
            // first thing read and it should not take a sentence to find out which
            // of the two this was.
            report.setIcon(result.verdict == core::ReachVerdict::Open
                               ? QMessageBox::Information
                               : QMessageBox::Warning);

            report.addButton(QMessageBox::Close);
            report.exec();
        });
    }

    // The owner's choice of service, when they have made one. Empty restores the
    // default inside ExternalReachCheck, so there is one place that decides it.
    m_reachCheck->setServiceTemplate(m_config.reachServiceUrl());

    if (m_reachCheck->isRunning()) {
        QMessageBox::information(this, tr("Check from outside"),
                                 tr("A check is already running."));
        return;
    }

    m_reachCheck->start(host, m_fileServer->port());
}

void MainWindow::onShowGuide()
{
    // Modeless, and that is the point of it rather than an oversight: the guide is
    // read *while* changing something, so it has to be possible to leave it open on
    // §4.2 and work through the Settings dialog beside it. A modal guide would have
    // to be closed to act on anything it says.
    //
    // Parented to this window, so it closes with the application and is deleted with
    // it. A second press raises the existing one rather than opening a stack of
    // identical windows.
    if (m_guide) {
        m_guide->raise();
        m_guide->activateWindow();
        return;
    }

    m_guide = new HelpDialog(this);
    m_guide->setAttribute(Qt::WA_DeleteOnClose);

    // Cleared on destruction, or the check above would raise a dangling pointer the
    // second time the button is pressed.
    connect(m_guide, &QObject::destroyed, this, [this] { m_guide = nullptr; });

    m_guide->show();
}

void MainWindow::onShowSettings()
{
    const core::SettingsDraft before = core::SettingsDraft::fromConfig(m_config);

    SettingsDialog dialog(before, this);

    // Held so refreshRemoteStatus() and the probe can push results into it. Cleared
    // before the dialog is destroyed, because a dangling pointer here would be
    // dereferenced by the next certificate renewal rather than at any point near the
    // mistake that caused it.
    m_settingsDialog = &dialog;

    dialog.setConfigFilePath(m_config.filePath());
    dialog.setManagedCertificateLocations(
        core::resolveTlsPath(m_config.tailscaleCertPath()),
        core::resolveTlsPath(m_config.tailscaleKeyPath()));

    dialog.setRemoteStatus(currentDiagnosis(), remoteUrl());
    dialog.setMethodInUse(core::describeRemoteMethod(m_method), m_methodNote);
    dialog.setTailscaleInfo(m_tailscale ? m_tailscale->executable() : QString(),
                            m_tailscale ? m_tailscale->versionLine() : QString());

    connect(&dialog, &SettingsDialog::recheckRequested,
            this,    &MainWindow::refreshRemoteStatus);

    connect(&dialog, &SettingsDialog::probeRequested, this, [this] {
        if (!m_probe) {
            m_probe = std::make_unique<core::ListenerProbe>();
            connect(m_probe.get(), &core::ListenerProbe::finished, this,
                    [this](bool reached, const QString& detail) {
                if (m_settingsDialog)
                    m_settingsDialog->setProbeResult(reached, detail);
            });
        }

        // The MagicDNS name rather than the overlay address, because it tests the
        // name resolving as well — and a name that does not resolve is the single
        // most common reason the link fails on another device while working here.
        const QString host = !m_remoteName.isEmpty() ? m_remoteName
                                                     : m_fileServer->localIP();

        m_probe->start(host, m_fileServer->port());
    });

    connect(&dialog, &SettingsDialog::testEmailRequested, this,
            [this](const core::SettingsDraft& draft) {
        if (!m_mail)
            m_mail = std::make_unique<core::SmtpClient>();

        if (m_mail->isBusy()) {
            if (m_settingsDialog) {
                m_settingsDialog->setEmailTestResult(
                    false, tr("a message is already being sent — try again in a "
                              "moment"));
            }
            return;
        }

        // Built from the draft, not from m_config. The point of the button is to try
        // what has just been typed, before committing it.
        core::SmtpAccount account;
        account.host     = draft.smtpHost;
        account.port     = static_cast<quint16>(draft.smtpPort);
        account.security = core::smtp::securityFromString(draft.smtpSecurity);
        account.username = draft.smtpUsername;
        account.password = draft.smtpPassword;
        account.fromAddress = draft.emailSender.trimmed().isEmpty()
                                  ? draft.smtpUsername
                                  : draft.emailSender;

        QObject::disconnect(m_mail.get(), nullptr, this, nullptr);

        connect(m_mail.get(), &core::SmtpClient::finished, this,
                [this](bool ok, const QString& detail) {
            // Guarded: the dialog is modal, but a test left running when it is
            // dismissed would otherwise deliver into a destroyed widget.
            if (m_settingsDialog)
                m_settingsDialog->setEmailTestResult(ok, detail);
        });

        // Deliberately says what it is for and nothing else. A test message that
        // looked like the real announcement would be indistinguishable from one, and
        // the owner would not know whether their link had actually changed.
        m_mail->send(account, draft.emailRecipient,
                     tr("NestDrive test message"),
                     tr("This is a test from NestDrive's settings.\n\n"
                        "If you are reading it, the mail settings work and the link "
                        "to your library will be sent here whenever it changes.\n"));
    });

    const int result = dialog.exec();
    m_settingsDialog = nullptr;

    if (result != QDialog::Accepted)
        return;                     // Nothing was written. See SettingsDialog.

    applySettings(before, dialog.draft());
}

void MainWindow::applySettings(const core::SettingsDraft& before,
                               const core::SettingsDraft& after)
{
    after.applyTo(m_config);

    if (!m_config.save()) {
        // Reported rather than assumed. Up to v0.7 this was the silent failure on
        // every Windows install: config.ini lived under Program Files, the write was
        // refused, and the only symptom was settings that forgot themselves at the
        // next launch.
        QMessageBox::warning(
            this, tr("Settings not saved"),
            tr("NestDrive could not write its settings file:\n\n%1\n\nThe changes "
               "apply to this session but will be forgotten when NestDrive closes.")
                .arg(m_config.filePath()));
    }

    // ── Applied live ──────────────────────────────────────────────────────────
    // Before anything else that might log, and live rather than at the next launch:
    // the reason to turn this on is to reproduce something, and being told to restart
    // first means reproducing it twice.
    if (before.verboseDiagnostics != after.verboseDiagnostics) {
        core::Logger::instance().setDetail(after.verboseDiagnostics
                                               ? core::LogDetail::Verbose
                                               : core::LogDetail::Normal);

        qInfo().noquote() << "[Log] Verbose diagnostics"
                          << (after.verboseDiagnostics ? "on — every request will be "
                                                         "recorded."
                                                       : "off.");
    }

    // The router holds the storage root by reference, so a change takes effect on
    // the next request with nothing to restart.
    if (before.nasRoot != after.nasRoot) {
        m_fileServer->setNasRoot(after.nasRoot);

        if (m_fileModel && m_fileTree) {
            m_fileModel->setRootPath(after.nasRoot);
            m_fileTree->setRootIndex(m_fileModel->index(after.nasRoot));
        }

        qInfo() << "[UI] Sharing" << after.nasRoot;
    }

    // ── Needs the remote path rebuilt ─────────────────────────────────────────
    if (before.method != after.method
        || before.connectionType != after.connectionType
        || before.tailscalePath != after.tailscalePath
        || before.autoDetectTailscale != after.autoDetectTailscale
        || before.useTailscaleCert != after.useTailscaleCert
        || before.tailscaleCertPath != after.tailscaleCertPath
        || before.tailscaleKeyPath != after.tailscaleKeyPath
        || before.certRenewDays != after.certRenewDays
        || before.ddnsHostname != after.ddnsHostname
        || before.ddnsUpdateHostname != after.ddnsUpdateHostname
        || before.ddnsUsername != after.ddnsUsername
        || before.ddnsPassword != after.ddnsPassword) {

        // The combo box on the control bar shows the same setting, so it has to
        // follow. Blocked, or setting it would re-enter onRemoteMethodChanged() and
        // run setUpRemoteAccess() a second time.
        if (m_remoteMethodBox) {
            const QSignalBlocker blocker(m_remoteMethodBox);
            if (const int index = m_remoteMethodBox->findData(int(after.method));
                index >= 0) {
                m_remoteMethodBox->setCurrentIndex(index);
            }
        }

        setUpRemoteAccess();
    }

    // ── Needs the server restarted ────────────────────────────────────────────
    if (!core::needsServerRestart(before, after) || !m_fileServer->isRunning()) {
        refreshAddressBar();
        return;
    }

    // Asked rather than done. A restart drops every transfer in progress, and
    // somebody who has just changed the port while a film is streaming to another
    // room should get to choose when that happens.
    const auto answer = QMessageBox::question(
        this, tr("Restart the server?"),
        tr("The port and the certificate are fixed while the server is listening, so "
           "this change does not take effect until it is restarted.\n\nRestart now? "
           "Any transfer in progress will stop."),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);

    if (answer != QMessageBox::Yes) {
        // Said plainly, so the window does not claim a setting is in force when it
        // is not.
        m_serverStatus->setToolTip(
            tr("Settings saved. The new port or certificate applies the next time "
               "the server is started."));
        return;
    }

    m_fileServer->stop();
    onToggleServer();                 // Re-reads the config and reloads the TLS pair.
}

void MainWindow::onRemoteMethodChanged(int index)
{
    const auto chosen = core::RemoteMethod(m_remoteMethodBox->itemData(index).toInt());

    m_config.setRemoteMethod(core::remoteMethodToString(chosen));

    // Logged rather than ignored. The method still changes for this session either
    // way, so a dialog here would be in the way; but a save that silently fails is
    // the bug that made every setting on an installed Windows build temporary, and
    // it should not be able to happen again without leaving a trace.
    if (!m_config.save())
        qWarning() << "[UI] ⚠️ Could not record the remote method choice.";

    // Re-run rather than prompt for a restart. Swapping the certificate in a running
    // server is already supported — it is what renewal does — so there is nothing
    // here that needs the process restarted.
    setUpRemoteAccess();
}

void MainWindow::showPortForwardingInstructions()
{
    const QString lanAddress = m_fileServer->localIP();
    const quint16 port       = m_config.serverPort();

    // The router's own address, guessed rather than known: Qt exposes no routing
    // table, and the one source that would know for certain — UPnP — is the thing
    // that just failed. Replacing the last octet with 1 is right on the overwhelming
    // majority of home networks, and it is offered as "usually" rather than stated,
    // because being confidently wrong about this sends somebody to a page that does
    // not exist.
    QString routerGuess;
    const QStringList octets = lanAddress.split(QLatin1Char('.'));
    if (octets.size() == 4) {
        routerGuess = QStringLiteral("%1.%2.%3.1")
                          .arg(octets.at(0), octets.at(1), octets.at(2));
    }

    QMessageBox dialog(this);
    dialog.setWindowTitle(tr("Forward the port"));
    dialog.setTextFormat(Qt::RichText);

    dialog.setText(
        tr("<p>Your router did not answer a UPnP search, so NestDrive cannot add the "
           "rule for you — UPnP is usually switched off in the router's own "
           "settings. Adding it by hand takes a minute.</p>"
           "<p>In your router's admin page, find <b>Port Forwarding</b> (sometimes "
           "<i>Virtual Server</i>, <i>NAT</i> or <i>Applications</i>) and create:</p>"
           "<table cellpadding='4'>"
           "<tr><td>External port</td><td><b><tt>%1</tt></b></td></tr>"
           "<tr><td>Internal port</td><td><b><tt>%1</tt></b></td></tr>"
           "<tr><td>Internal address</td><td><b><tt>%2</tt></b></td></tr>"
           "<tr><td>Protocol</td><td><b><tt>TCP</tt></b></td></tr>"
           "</table>"
           "<p><b>The internal address above is this machine, right now.</b> It is "
           "the single most common thing to get wrong: a machine usually has several "
           "addresses, and only the one shown here is the one on your network. Check "
           "it against what you typed into the router.</p>"
           "<p>Your router hands that address out on a lease, so it can change when "
           "this machine reconnects — and the rule would then point at whatever "
           "device took it. Reserve it for this machine in the router's DHCP "
           "settings, or set it statically here.</p>")
            .arg(QString::number(port), lanAddress));

    QPushButton* openRouter = nullptr;
    if (!routerGuess.isEmpty()) {
        openRouter = dialog.addButton(tr("Open %1").arg(routerGuess),
                                      QMessageBox::ActionRole);
    }

    QPushButton* copyAddress =
        dialog.addButton(tr("Copy the address"), QMessageBox::ActionRole);

    dialog.addButton(QMessageBox::Close);
    dialog.exec();

    if (openRouter && dialog.clickedButton() == openRouter) {
        // The browser rather than anything embedded. A router admin page is a login
        // form for equipment the owner controls, and it belongs in the browser that
        // already has their password saved — not in a window NestDrive put around it.
        QDesktopServices::openUrl(
            QUrl(QStringLiteral("http://%1/").arg(routerGuess)));
        return;
    }

    if (dialog.clickedButton() == copyAddress)
        QGuiApplication::clipboard()->setText(lanAddress);
}

void MainWindow::onForwardPort()
{
    if (!m_upnp || !m_upnp->isAvailable()) {
        showPortForwardingInstructions();
        return;
    }

    const QString client = m_fileServer->localIP();
    const quint16 port   = m_config.serverPort();

    if (QMessageBox::question(
            this, tr("Forward the port"),
            tr("Ask the router to forward port %1 to this machine at %2?\n\n"
               "This adds a rule to the router, which anyone on the internet can "
               "then use to reach NestDrive. Accounts still apply.")
                .arg(QString::number(port), client))
        != QMessageBox::Yes) {
        return;
    }

    // One-shot connections: this button can be pressed again, and leaving the old
    // ones attached would show one message box per previous press.
    auto* context = new QObject(this);

    connect(m_upnp.get(), &core::UpnpClient::portMappingFinished, context,
            [this, context, port](bool succeeded) {
        context->deleteLater();

        if (succeeded) {
            QMessageBox::information(
                this, tr("Forward the port"),
                tr("Port %1 is now forwarded. Test it from a phone on mobile data "
                   "with Wi-Fi switched off — that is the only test that proves it.")
                    .arg(QString::number(port)));
        }
    });

    connect(m_upnp.get(), &core::UpnpClient::failed, context,
            [this, context](const QString& reason) {
        context->deleteLater();

        QMessageBox::warning(this, tr("Forward the port"),
                             tr("The router refused: %1").arg(reason));
    });

    m_upnp->requestPortMapping(port, port, client, QStringLiteral("NestDrive"));
}

void MainWindow::onShowRemoteAccess()
{
    // Looped rather than recursive, which is what Re-check used to do: calling this
    // function again from inside itself left the previous QMessageBox alive with its
    // nested event loop still running, one pair per press. Ten presses meant ten
    // nested loops and ten live dialogs, unwound in reverse when the last was closed.
    while (showRemoteAccessOnce()) {
        // showRemoteAccessOnce() returns true when the owner asked to look again.
    }
}

bool MainWindow::showRemoteAccessOnce()
{
    QString body = tr("<b>Connection:</b> %1<br>%2")
                       .arg(core::describeConnectionType(m_connection),
                            m_connectionCheck ? m_connectionCheck->explanation()
                                              : tr("Not checked yet."));

    body += tr("<hr><b>Method:</b> %1").arg(core::describeRemoteMethod(m_method));

    if (!m_methodNote.isEmpty())
        body += tr("<br>%1").arg(m_methodNote);

    switch (m_method) {
    case core::RemoteMethod::Public: {
        body += tr("<p>Reachable by anyone at:</p><p><tt>%1</tt></p>"
                   "<p>Nothing needs installing on the viewing device. The port must "
                   "be forwarded on the router — there is a button for that if the "
                   "router allows it.</p>")
                    .arg(remoteUrl());

        // First, because it makes everything below it moot: if the hostname does not
        // resolve here, no certificate and no port-forwarding rule will help.
        if (!m_ddnsNote.isEmpty()) {
            body += tr("<hr><p><b>The hostname does not point at this machine.</b></p>"
                       "<p>%1</p>")
                        .arg(m_ddnsNote.toHtmlEscaped()
                                 .replace(QStringLiteral("\n\n"),
                                          QStringLiteral("</p><p>")));
        }

        const QList<QSslCertificate> chain =
            QSslCertificate::fromPath(core::resolveTlsPath(m_config.certPath()),
                                  QSsl::Pem);
        const QSslCertificate leaf =
            chain.isEmpty() ? QSslCertificate() : chain.first();

        if (core::CertRenewer::covers(leaf, m_config.ddnsHostname())) {
            body += tr("<p>Certificate valid until %1. NestDrive does not manage "
                       "this one — the tool that issued it renews it.</p>")
                        .arg(leaf.expiryDate()
                                 .toString(QStringLiteral("d MMMM yyyy")));
        } else {
            body += tr("<p><b>No certificate for this name yet,</b> so browsers will "
                       "warn. Get one once with win-acme:</p>"
                       "<p><tt>wacs.exe --target manual --host %1 "
                       "--store pemfiles --pemfilespath .</tt></p>"
                       "<p>That needs port 80 forwarded as well, for the challenge. "
                       "It installs its own renewal task, so this is a one-off.</p>")
                        .arg(m_config.ddnsHostname().toHtmlEscaped());
        }
        break;
    }

    case core::RemoteMethod::Tailscale: {
        // The diagnosis rather than a hand-written branch per case. This dialog used
        // to carry its own three-way guess at what was wrong, which could and did
        // disagree with the banner and with the log about the same machine.
        const core::RemoteDiagnosis diagnosis = currentDiagnosis();

        body += tr("<hr><p><b>%1</b></p><p>%2</p>")
                    .arg(diagnosis.headline.toHtmlEscaped(),
                         diagnosis.detail.toHtmlEscaped());

        for (const QString& warning : diagnosis.warnings) {
            // Escaped: another program's text in rich text, where an angle bracket
            // would be read as markup and hide the rest of the line.
            body += tr("<p><b>Tailscale reports:</b> %1</p>")
                        .arg(warning.toHtmlEscaped());
        }

        if (!diagnosis.nextStep.isEmpty())
            body += tr("<p><b>Next:</b> %1</p>").arg(diagnosis.nextStep.toHtmlEscaped());

        if (!remoteUrl().isEmpty()) {
            body += tr("<p>Reachable at:</p><p><tt>%1</tt></p>")
                        .arg(remoteUrl().toHtmlEscaped());
        }

        body += tr("<p>%1</p>").arg(core::tailscaleViewingRequirements().toHtmlEscaped());

        if (const QDateTime expiry =
                m_certRenewer ? m_certRenewer->currentExpiry() : QDateTime();
            expiry.isValid() && m_fileServer->useHttps()) {
            body += tr("<p>Certificate valid until %1, renewed automatically while "
                       "NestDrive is running.</p>")
                        .arg(expiry.toString(QStringLiteral("d MMMM yyyy")));
        }

        if (m_certRenewer && !m_certRenewer->lastError().isEmpty()) {
            // Escaped: another program's stderr being placed in rich text, where an
            // angle bracket would be read as markup and hide the rest.
            body += tr("<p>Last problem: %1</p>")
                        .arg(m_certRenewer->lastError().toHtmlEscaped());
        }
        break;
    }

    case core::RemoteMethod::Auto:
    case core::RemoteMethod::LanOnly:
        if (m_connection == core::ConnectionType::CarrierNat) {
            body += tr("<p>This connection is behind the provider's NAT, so "
                       "forwarding a port cannot work. Install Tailscale on this "
                       "machine and on each device you want to view from, sign them "
                       "into the same account, and the library becomes reachable from "
                       "anywhere.</p>");
        } else {
            body += tr("<p>Not reachable from outside this network. Either install "
                       "Tailscale, or — with a public address — set a DDNS hostname "
                       "and forward the port.</p>");
        }

        body += tr("<p>See <tt>docs/REMOTE-ACCESS.md</tt>.</p>");
        break;
    }

    // The local address as well. Both are true at once and they are not
    // interchangeable: this one is faster in the house and works with no remote
    // access configured at all.
    if (m_fileServer->isRunning()) {
        body += tr("<hr><p>On this network: <tt>%1://%2:%3</tt></p>")
                    .arg(scheme(),
                         m_fileServer->localIP(),
                         QString::number(m_fileServer->port()));
    }

    QMessageBox dialog(this);
    dialog.setWindowTitle(tr("Remote access"));
    dialog.setTextFormat(Qt::RichText);
    dialog.setText(body);

    QPushButton* forward = nullptr;
    QPushButton* outside = nullptr;

    if (m_method == core::RemoteMethod::Public) {
        forward = dialog.addButton(tr("Forward the port"), QMessageBox::ActionRole);

        // Offered only on this path, because it is the only one where the answer
        // could be no. The tailnet does not traverse anything that could refuse it,
        // and local-network-only is not meant to be reachable from outside at all.
        //
        // Worth more than everything above it in this dialog put together: every
        // other line is inferred from inside the network, and the one question that
        // matters cannot be answered from here.
        outside = dialog.addButton(tr("Check from outside"),
                                   QMessageBox::ActionRole);
    }

    // Re-check, because this dialog is most often opened immediately after changing
    // something — signing into Tailscale, enabling MagicDNS — and closing the
    // application to find out whether it worked is not a reasonable thing to ask.
    QPushButton* recheck = dialog.addButton(tr("Re-check"), QMessageBox::ActionRole);

    QPushButton* settings =
        dialog.addButton(tr("Settings…"), QMessageBox::ActionRole);

    dialog.addButton(QMessageBox::Close);
    dialog.exec();

    // clickedButton() rather than the exec() result. For a custom button exec()
    // returns nothing meaningful, and dismissing the dialog with the window close
    // button would have compared unequal to Close — which would have added a rule to
    // the router on the strength of somebody closing a dialog.
    QAbstractButton* clicked = dialog.clickedButton();

    if (forward && clicked == forward) {
        onForwardPort();
        return false;
    }

    if (outside && clicked == outside) {
        onCheckFromOutside();
        return false;
    }

    if (clicked == settings) {
        onShowSettings();
        return false;
    }

    if (clicked == recheck) {
        refreshRemoteStatus();
        return true;                  // Reopened by the caller, with the new answer.
    }

    return false;
}

// ── UI Builder ────────────────────────────────────────────────────────────────

/**
 * @brief Constructs and arranges all UI widgets inside the main window.
 *
 * Layout structure:
 *  QMainWindow
 *  ├── QToolBar (m_toolBar) — Settings, Storage folder, Remote access, Accounts
 *  └── central QWidget
 *      └── QVBoxLayout — vertical stack
 *          ├── QHBoxLayout — Start/Stop, short status, method selector
 *          ├── m_localRow   — "On this network" address + Copy
 *          ├── m_remoteRow  — "From anywhere" address + Copy
 *          ├── m_accountWarning
 *          ├── m_certWarning
 *          └── m_fileTree
 *
 * Nothing in that stack grows with the length of an address, which is the property
 * the previous layout lacked: it concatenated both URLs into one QLabel on the
 * control bar, and a QLabel asks for as much width as its text needs.
 */
void MainWindow::setupUI()
{
    // Every QMainWindow needs a central widget — it fills the window area.
    // All other widgets are placed inside this central widget.
    QWidget* central = new QWidget(this);
    setCentralWidget(central);

    // Main vertical layout — stacks the control bar on top, file tree below.
    auto* mainLayout = new QVBoxLayout(central);
    mainLayout->setContentsMargins(8, 8, 8, 8); // 8px padding on all four sides
    mainLayout->setSpacing(6);                   // 6px gap between child widgets

    // ── Server Control Bar ────────────────────────────────────────────────────
    // A horizontal row at the top containing the Start/Stop button and status label.
    auto* barLayout = new QHBoxLayout();

    // Start/Stop button — clicking toggles the HTTP file server on/off.
    m_serverBtn = new QPushButton("▶  Start Server", this);
    m_serverBtn->setFixedHeight(32); // Fixed height keeps the bar compact
    connect(m_serverBtn, &QPushButton::clicked,
            this,         &MainWindow::onToggleServer);

    // Status label — short state only. The addresses live in their own rows below,
    // because a label's width hint is the width of its text and a MagicDNS name in
    // here was enough to push the window wider than the screen.
    m_serverStatus = new QLabel("Server stopped", this);
    m_serverStatus->setStyleSheet("color: #888;"); // Grey = inactive

    // Ignored horizontally so that even a long error message — a TLS failure naming
    // a path, say — cannot widen the window. The label takes whatever space the row
    // has left and elides nothing, because the text put in it is kept short; the
    // tooltip carries the full version.
    m_serverStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    // Which way out of the house. Automatic is right for almost everybody — the two
    // paths suit different connections and NestDrive can tell which this is — but the
    // choice is exposed because the preference is sometimes not about capability: on
    // a connection that can carry a public link, somebody may still want the overlay
    // so that nothing is exposed publicly at all.
    m_remoteMethodBox = new QComboBox(this);
    m_remoteMethodBox->setFixedHeight(32);
    m_remoteMethodBox->setToolTip(
        tr("How the library is reached from outside this network"));

    for (const auto method : { core::RemoteMethod::Auto,
                               core::RemoteMethod::Tailscale,
                               core::RemoteMethod::Public,
                               core::RemoteMethod::LanOnly }) {
        m_remoteMethodBox->addItem(core::describeRemoteMethod(method), int(method));
    }

    {
        // Set before the signal is connected. Doing it after would fire the handler
        // during construction and re-run setup for a value that had not changed.
        const int index = m_remoteMethodBox->findData(
            int(core::remoteMethodFromString(m_config.remoteMethod())));

        if (index >= 0)
            m_remoteMethodBox->setCurrentIndex(index);
    }

    connect(m_remoteMethodBox, &QComboBox::currentIndexChanged,
            this,              &MainWindow::onRemoteMethodChanged);

    // Only the three controls that belong together stay on this row. Everything else
    // went into the toolbar below, which can overflow; this row cannot.
    barLayout->addWidget(m_serverBtn);
    barLayout->addWidget(m_serverStatus, 1);
    barLayout->addWidget(m_remoteMethodBox);

    mainLayout->addLayout(barLayout);

    // ── Secondary controls ────────────────────────────────────────────────────
    // A toolbar, so a window too narrow for all four moves the rest behind an
    // overflow arrow rather than demanding to be made wider.
    m_toolBar = addToolBar(tr("Main"));
    m_toolBar->setMovable(false);
    m_toolBar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    const auto addAction = [this](const QString&              text,
                                  QStyle::StandardPixmap      icon,
                                  const QString&              tip,
                                  void (MainWindow::*handler)()) {
        QAction* action = m_toolBar->addAction(style()->standardIcon(icon), text);
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        return action;
    };

    // First, and with no ellipsis in the name, because it is now the answer to most
    // questions about this application: everything that used to require finding and
    // editing config.ini is in there.
    addAction(tr("Settings"), QStyle::SP_FileDialogDetailedView,
              tr("Storage folder, port, remote access, certificates"),
              &MainWindow::onShowSettings);

    addAction(tr("Storage folder"), QStyle::SP_DirOpenIcon,
              tr("Choose which folder is shared"),
              &MainWindow::onChooseFolder);

    addAction(tr("Remote access"), QStyle::SP_DriveNetIcon,
              tr("How to reach the library from outside this network"),
              &MainWindow::onShowRemoteAccess);

    m_accountsAction = addAction(tr("Accounts"), QStyle::SP_DialogYesButton,
                                 tr("Create and manage sign-in accounts"),
                                 &MainWindow::onManageAccounts);

    // Last, and in the window rather than only on a website. The guide is most wanted
    // exactly when remote access is not working, which is sometimes the same thing as
    // the network not working — so help that needs the internet to read is help that
    // is missing when it is needed.
    addAction(tr("User guide"), QStyle::SP_DialogHelpButton,
              tr("Setting up remote access, port forwarding, email and HTTPS"),
              &MainWindow::onShowGuide);

    // ── Addresses ─────────────────────────────────────────────────────────────
    // Both are true at once and they are not interchangeable: the local one is
    // faster in the house and works with remote access switched off entirely, and
    // the remote one is the only one that works from a phone on mobile data.
    QLabel*      localCaption = nullptr;
    QPushButton* copyLocal    = nullptr;

    m_localRow = buildAddressRow(tr("On this network"), &localCaption,
                                 &m_localAddress, &copyLocal, central);

    connect(copyLocal, &QPushButton::clicked, this, [this, copyLocal] {
        confirmCopy(copyLocal, m_localAddress->text());
    });

    m_remoteRow = buildAddressRow(tr("From anywhere"), &m_remoteCaption,
                                  &m_remoteAddress, &m_copyRemoteBtn, central);

    connect(m_copyRemoteBtn, &QPushButton::clicked,
            this, &MainWindow::onCopyLink);

    // A third row, shown only on the public path: the same server reached by bare
    // address instead of by name. It exists because the two fail in opposite
    // circumstances — the name survives an address change but is useless while a DDNS
    // update is late, wrong, or silently not happening, and the address always reaches
    // the house right now but goes stale when the provider reassigns it.
    //
    // That is not a hypothetical pair of failures. The hostname on this project's own
    // test connection sat eleven days stale while the window went on offering it as
    // the only link, and a bare-address link would have worked throughout.
    m_directRow = buildAddressRow(tr("Direct address"), &m_directCaption,
                                  &m_directAddress, &m_copyDirectBtn, central);

    connect(m_copyDirectBtn, &QPushButton::clicked, this, [this] {
        const QString url = directUrl();
        if (url.isEmpty())
            return;

        confirmCopy(m_copyDirectBtn, url);
        qInfo().noquote() << "[UI] Copied" << url << "to the clipboard.";
    });

    mainLayout->addWidget(m_localRow);
    mainLayout->addWidget(m_remoteRow);
    mainLayout->addWidget(m_directRow);

    // Standing warning while the server is open to anyone who can reach the port.
    // Visible in the window rather than only in the log, because the log is not
    // where someone decides whether to forward a port.
    m_accountWarning = new QLabel(this);
    m_accountWarning->setWordWrap(true);
    m_accountWarning->setStyleSheet(
        "background: #4a2000; color: #ffd9a0; padding: 6px; border-radius: 4px;");
    m_accountWarning->setVisible(false);
    mainLayout->addWidget(m_accountWarning);

    // Same treatment for a certificate about to lapse. Worth its own banner rather
    // than sharing the one above: an expired certificate does not expose anything,
    // it just stops every device trusting the server, and the two need different
    // actions from the owner.
    m_certWarning = new QLabel(this);
    m_certWarning->setWordWrap(true);
    m_certWarning->setStyleSheet(
        "background: #4a2000; color: #ffd9a0; padding: 6px; border-radius: 4px;");
    m_certWarning->setVisible(false);
    mainLayout->addWidget(m_certWarning);

    // ── File Browser ──────────────────────────────────────────────────────────
    // Shows the contents of the NAS storage drive (E:/) in a tree view.
    // Falls back to the user's home folder if E:/ doesn't exist on this machine.

    QString nasRoot = m_config.nasRoot(); // Read NAS root path from config.ini (e.g. "E:/");
    QDir dir(nasRoot);
    if (!dir.exists()) {
        // E:/ not found — fall back gracefully instead of crashing
        nasRoot = QDir::homePath();
        qDebug() << "[NAS] " << nasRoot << " not found, falling back to:" << nasRoot;
    }

    // QFileSystemModel provides live filesystem data to the tree view.
    // It watches the directory for changes (new files, deletions etc.) automatically.
    m_fileModel = new QFileSystemModel(this);
    m_fileModel->setRootPath(nasRoot); // Sets which directory to start scanning from

    // QTreeView renders the filesystem model as an expandable tree.
    m_fileTree = new QTreeView(this);
    m_fileTree->setModel(m_fileModel);

    // setRootIndex tells the tree to show nasRoot as the top-level folder,
    // hiding all parent directories above it (e.g. C:/, D:/ won't appear)
    m_fileTree->setRootIndex(m_fileModel->index(nasRoot));
    m_fileTree->setColumnWidth(0, 300);                              // Name column width
    m_fileTree->setSortingEnabled(true);                             // Allow column sorting
    m_fileTree->header()->setSectionResizeMode(QHeaderView::Interactive); // User can resize columns

    // Add the file browser below the control bar — takes up remaining space
    mainLayout->addWidget(m_fileTree);
}

// ── Server Toggle Slot ────────────────────────────────────────────────────────

/**
 * @brief Called when the Start/Stop button is clicked.
 *
 * Acts as a toggle — checks current state and either starts or stops the server.
 * The UI update (button text, status label) happens via the serverStarted and
 * serverStopped signals emitted by FileServer, keeping this function simple.
 *
 * What this does:
 *   When the user clicks "▶ Start Server" we now:
 *     1. Read useHttps / certPath / keyPath from config.ini via AppConfig.
 *     2. If useHttps=true, call loadTlsFiles() and abort with a message if
 *        the cert/key files cannot be loaded.
 *     3. Call setUseHttps() to arm HTTPS mode in FileServer.
 *     4. Call start() as before — the server now accepts TLS connections.
 *   onServerStarted now shows https:// in the status label.
 */
void MainWindow::onToggleServer()
{
    if (m_fileServer->isRunning()) {
        m_fileServer->stop();
        return;
    }

    // ── Read config ───────────────────────────────────────────────────────
    m_fileServer->setNasRoot(m_config.nasRoot());

    // ── Which certificate, if any ─────────────────────────────────────────
    // The decision itself is core::chooseTls(), which is pure and covered by
    // tst_tlsselection. It used to live here, inline, and was wrong in a way no test
    // could have caught: it consulted useHttps first, so on the Tailscale path
    // useHttps=true pinned the server to the owner's cert.pem — which a fresh install
    // does not have, making the setting named "use HTTPS" the one that stopped the
    // server starting at all.
    const QString ownerCertificate = m_config.certPath();
    const QString ownerKey         = m_config.keyPath();
    const QString managedCertificate = m_config.tailscaleCertPath();
    const QString managedKey         = m_config.tailscaleKeyPath();

    const auto bothExist = [](const QString& first, const QString& second) {
        return QFile::exists(core::resolveTlsPath(first))
               && QFile::exists(core::resolveTlsPath(second));
    };

    const core::TlsChoice choice =
        core::chooseTls(m_method,
                        m_config.useHttps(),
                        ownerCertificate, ownerKey,
                        bothExist(ownerCertificate, ownerKey),
                        managedCertificate, managedKey,
                        bothExist(managedCertificate, managedKey));

    qInfo().noquote() << "[TLS]" << choice.reason;

    m_fileServer->setUseHttps(choice.useHttps);

    if (choice.useHttps
        && !m_fileServer->loadTlsFiles(choice.certificatePath, choice.privateKeyPath)) {

        if (choice.mustSucceed) {
            // The owner asked for HTTPS with their own certificate. Falling back to
            // plaintext here would be the worst outcome available: they would hand
            // out a link believing it was encrypted.
            reportStartFailure(tr("The certificate could not be loaded"),
                               m_fileServer->tlsErrorString());
            return;
        }

        // NestDrive's own certificate, and it will not load — a half-written file
        // from a renewal that died mid-write is the realistic cause. Serving the
        // library over HTTP beats refusing to serve it, and the next renewal check
        // replaces the file.
        qWarning() << "[Remote] ⚠️ Ignoring an unreadable managed certificate:"
                   << m_fileServer->tlsErrorString();
        m_fileServer->setUseHttps(false);
    }

    // ── Start server (HTTP or HTTPS depending on setUseHttps above) ───────
    if (!m_fileServer->start(m_config.serverPort())) {
        // Three different causes used to be reported as "port already in use", which
        // is the only one of them the owner cannot fix in Settings. The socket's own
        // message distinguishes a port in use from a privileged port and from an
        // address that has gone away.
        const QString listenError = m_fileServer->listenErrorString();
        const QString tlsError    = m_fileServer->tlsErrorString();

        reportStartFailure(
            tr("The server could not start on port %1")
                .arg(QString::number(m_config.serverPort())),
            !tlsError.isEmpty() && listenError.isEmpty() ? tlsError : listenError);
    }
}

void MainWindow::reportStartFailure(const QString& headline, const QString& detail)
{
    m_serverStatus->setStyleSheet("color: #ff4444; font-weight: bold;");

    // Headline in the label, which must stay short enough not to widen the window,
    // and the reason in the banner, which wraps. The reason is another component's
    // message and can be a sentence naming a path.
    m_serverStatus->setText(tr("⚠️ %1").arg(headline));
    m_serverStatus->setToolTip(detail);

    if (m_certWarning) {
        m_certWarning->setTextFormat(Qt::PlainText);
        m_certWarning->setText(detail.isEmpty()
                                   ? headline
                                   : QStringLiteral("⚠️ %1: %2").arg(headline, detail));
        m_certWarning->setVisible(true);
    }

    qWarning().noquote() << "[Server] ⚠️" << headline << "—" << detail;
}

// ─────────────────────────────────────────────────────────────────────────────
void MainWindow::refreshAddressBar()
{
    if (!m_localRow || !m_remoteRow)
        return;

    const bool running = m_fileServer->isRunning();

    if (!running) {
        m_localRow->setVisible(false);
        m_remoteRow->setVisible(false);
        m_directRow->setVisible(false);
        return;
    }

    // Independent of the remote row below, which returns early when there is no
    // hostname. That early return is exactly the case where this row matters most:
    // no hostname configured, or one that resolves nowhere, and a bare address is
    // then the only link the window can honestly offer.
    const QString direct = directUrl();
    if (direct.isEmpty()) {
        m_directRow->setVisible(false);
    } else {
        m_directCaption->setText(tr("Direct address"));
        m_directAddress->setText(direct);
        m_directAddress->setCursorPosition(0);
        m_directAddress->setToolTip(
            tr("The same server reached by address instead of by name. Works now, and "
               "stops working whenever your provider hands out a new address. Always "
               "plain HTTP: no certificate can be issued for a bare address."));
        m_directRow->setVisible(true);
    }

    const QString local = m_fileServer->localIP();
    if (local.isEmpty()) {
        m_localRow->setVisible(false);
    } else {
        m_localAddress->setText(QStringLiteral("%1://%2:%3")
                                    .arg(scheme(), local,
                                         QString::number(m_fileServer->port())));
        m_localAddress->setCursorPosition(0);
        m_localRow->setVisible(true);
    }

    const QString remote = remoteUrl();
    if (remote.isEmpty()) {
        m_remoteRow->setVisible(false);
        return;
    }

    // Named by the method, not by a generic caption. "From anywhere" is true of a
    // public link and misleading for Tailscale, where it means anywhere on the
    // tailnet — and that difference is the whole of the misunderstanding this release
    // is trying to clear up.
    m_remoteCaption->setText(m_method == core::RemoteMethod::Tailscale
                                 ? tr("On your tailnet")
                                 : tr("From anywhere"));

    m_remoteAddress->setText(remote);
    m_remoteAddress->setCursorPosition(0);
    m_remoteAddress->setToolTip(
        m_method == core::RemoteMethod::Tailscale
            ? tr("Open this on a device signed into the same Tailscale account.")
            : tr("Anybody can open this, as long as the port is forwarded."));

    m_remoteRow->setVisible(true);
}

void MainWindow::onServerStarted(QString ip, quint16 port)
{
    Q_UNUSED(ip);
    Q_UNUSED(port);

    // Short, and deliberately so: the addresses go in their own rows, where their
    // length cannot affect the window's width. The old text concatenated both URLs
    // into this label.
    m_serverStatus->setStyleSheet("color: #00cc44; font-weight: bold;");
    m_serverStatus->setText(scheme() == QLatin1String("https")
                                ? tr("● Running — HTTPS")
                                : tr("● Running — HTTP"));
    m_serverStatus->setToolTip(QString());
    m_serverBtn->setText("■ Stop Server");

    refreshAddressBar();

    // The other half of the pair with updateRemoteUi(). Remote access is usually
    // already settled by the time the owner presses Start, and in that case nothing
    // further is coming that would trigger an announcement — so without this the
    // link would wait for the next method change to be sent.
    announceLinkIfChanged();

    // Checked on start rather than only when the renewer's daily timer fires, so an
    // application that has been closed for two months says something immediately
    // instead of looking fine until the first tick.
    if (m_certRenewer && m_certWarning) {
        const QDateTime expiry = m_certRenewer->currentExpiry();

        if (expiry.isValid()
            && core::CertRenewer::shouldRenew(expiry,
                                              QDateTime::currentDateTimeUtc(),
                                              m_config.certRenewDays())) {
            m_certWarning->setText(
                tr("⚠️ The HTTPS certificate expires on %1. Renewal will be "
                   "attempted automatically; see Remote access for details.")
                    .arg(expiry.toString(QStringLiteral("d MMMM yyyy"))));
            m_certWarning->setVisible(true);
        }
    }
}

/**
 * @brief Called automatically when FileServer emits serverStopped().
 *
 * Resets the status label and button back to their default stopped state.
 */
void MainWindow::onServerStopped()
{
    // Grey = server is inactive
    m_serverStatus->setStyleSheet("color: #888;");
    m_serverStatus->setText("Server stopped");

    // Change button label back to show start action
    m_serverBtn->setText("▶  Start Server");

    refreshAddressBar();
}
