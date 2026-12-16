#include <QApplication>
#include <QDebug>
#include <QIcon>

#include "app/Paths.h"
#include "core/Diagnostics/Logger.h"
#include "core/Tls/TlsConfig.h"
#include "db/Database.h"
#include "ui/MainWindow.h"
#include "ui/TrayManager.h"

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);   // Keep running in tray when window closed

    // Before anything touches QStandardPaths or QSettings — both derive their
    // locations from the application and organization names. That now includes
    // config.ini, which from v0.7 lives in the per-user data directory rather than
    // beside the executable: calling this late would put the settings somewhere
    // named after the executable instead, which differs between a development build
    // and an installed one.
    app::configureApplicationMetadata();

    // ── Logging ───────────────────────────────────────────────────────────
    // As early as possible, and before the database: everything below this line can
    // warn, and until v0.9 none of those warnings reached anywhere a user could read.
    // A GUI build on Windows sends them to OutputDebugString and a macOS bundle
    // launched from Finder sends them to a stdout nobody is watching, so the whole
    // startup sequence — including which TLS backend Qt actually loaded — was being
    // formatted and discarded.
    //
    // Deliberately not fatal when it fails. The handler is installed either way and
    // still chains to Qt's own, so a read-only profile costs the log file and nothing
    // else. Refusing to start a file server because it could not open a log would be
    // a poor trade.
    const bool logging = core::Logger::instance().start(app::paths::logDirectory());

    // Recorded on every launch rather than only on failure, because "where does the
    // log go" is asked far more often than it is answered, and the answer differs
    // between a development build and an installed one.
    if (logging) {
        qInfo().noquote() << "[Log] Writing to"
                          << core::Logger::instance().filePath();
    } else {
        qWarning() << "[Log] No writable log location — console output only.";
    }

    // Here rather than in MainWindow, because it is a property of the process and not
    // of the window, and because the one question it answers is the one that cost two
    // rounds of investigation on macOS: a handshake that fails after the certificate
    // loads, the socket binds and the firewall allows it is a handshake with no TLS
    // library underneath. QSslSocket::supportsSsl() being false says so in one line.
    // Which build this actually is, before anything else is reported about it. A
    // pre-release cannot say so in its version number — project(VERSION ...) takes
    // only MAJOR.MINOR.PATCH — so without this line three candidates of the same
    // version are indistinguishable in a report from whoever tested them.
    if (const QString build = app::buildId(); !build.isEmpty()) {
        qInfo().noquote() << "[Startup] NestDrive"
                          << QCoreApplication::applicationVersion()
                          << "— build" << build << "(not a release build)";
    } else {
        qInfo().noquote() << "[Startup] NestDrive"
                          << QCoreApplication::applicationVersion();
    }

    qInfo().noquote() << "[TLS] Backend:" << core::describeTlsBackend();

    // Flushed on the way out, since the buffered tail of a session is the part most
    // worth having and aboutToQuit is the last point at which anything is still alive.
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, [] {
        qInfo() << "[Log] Session ending.";
        core::Logger::instance().flush();
    });

    // Set on the application rather than per-window, so every window, dialog and
    // message box inherits it without having to remember to.
    //
    // This is the icon the running application shows — title bar, Alt-Tab, taskbar
    // button, Dock. It is NOT the icon the operating system shows for the installed
    // executable in Explorer or Finder: those are read from the file itself, which
    // needs a .ico compiled into the binary on Windows and a .icns inside the bundle
    // on macOS. Both are generated during packaging; see docs/CI-CD.md.
    //
    // SVG rather than a set of PNG sizes because QIcon renders it at whatever size is
    // asked for, so one file covers a 16px title bar and a 256px Alt-Tab preview with
    // no resampling. It needs Qt's SVG icon plugin, which is deployed on all three
    // platforms — and if it were ever missing, the icon is simply absent rather than
    // the application failing to start.
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/web/icon.svg")));

    // ── Persistence ───────────────────────────────────────────────────────
    // Opened here so it outlives every window, and so a schema problem is
    // reported at startup rather than on the first query.
    //
    // A failure is not fatal in v0.6: nothing yet depends on the database, and
    // refusing to start would take away LAN file access for a problem the user
    // cannot see. Once authentication lands in step 13 this becomes fatal,
    // because serving files without being able to check a session is worse than
    // not serving them at all.
    db::Database database;
    const QString databasePath = app::paths::databaseFile();

    if (databasePath.isEmpty()) {
        qWarning() << "[DB] ❌ No writable application data location. "
                      "Database features are disabled.";
    } else if (!database.open(databasePath)) {
        qWarning() << "[DB] ❌" << database.lastError();
        qWarning() << "[DB] ⚠️ Continuing without the database. "
                      "Authentication will require this to be fixed.";
    } else {
        qInfo() << "[DB] ✅ Opened" << database.filePath()
                << "| schema version" << database.schemaVersion();
    }

    MainWindow window(&database);
    window.show();

    TrayManager tray(&window);

    return app.exec();
}
