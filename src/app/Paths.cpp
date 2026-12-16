#include "app/Paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>

namespace {

/** Returns @p path, creating it if needed. Empty string when creation fails. */
QString ensureDirectory(const QString& path)
{
    if (path.isEmpty())
        return QString();

    if (!QDir().mkpath(path))
        return QString();

    return path;
}

} // namespace

namespace app {

void configureApplicationMetadata()
{
    // QStandardPaths builds its locations from these, so they have to be set
    // before any of them is queried.
    QCoreApplication::setApplicationName(QStringLiteral("NestDrive"));

    // organizationName is deliberately left unset. With it set, AppDataLocation
    // becomes "<AppData>/<Organization>/<Application>", and since both names
    // would be "NestDrive" that yields a pointless nested
    // "NestDrive/NestDrive/" directory. Leaving it empty gives a plain
    // "<AppData>/NestDrive". Nothing here relies on it: config.ini is opened by
    // explicit path through configFile() rather than through QSettings' native
    // location, so changing this would not move anybody's settings.

    // Shown in the window title and reported in bug reports. Without it the title
    // carried a hardcoded "v0.5" for the whole of v0.6 and v0.7.
#ifdef NESTDRIVE_VERSION_STRING
    QCoreApplication::setApplicationVersion(
        QStringLiteral(NESTDRIVE_VERSION_STRING));
#endif
}

QString buildId()
{
#ifdef NESTDRIVE_BUILD_ID_STRING
    return QStringLiteral(NESTDRIVE_BUILD_ID_STRING);
#else
    return QString();
#endif
}

namespace paths {

QString dataDirectory()
{
    return ensureDirectory(
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
}

QString cacheDirectory()
{
    return ensureDirectory(
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
}

QString logDirectory()
{
    const QString directory = dataDirectory();
    if (directory.isEmpty())
        return QString();

    return ensureDirectory(
        QDir(directory).absoluteFilePath(QStringLiteral("logs")));
}

QString configFile()
{
    // Created here, unlike databaseFile() below: AppConfig has to be able to write
    // the file on first launch, and QSettings will not make a missing parent.
    const QString directory = dataDirectory();
    if (directory.isEmpty())
        return QString();

    return QDir(directory).absoluteFilePath(QStringLiteral("config.ini"));
}

QString databaseFile()
{
    const QString directory =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (directory.isEmpty())
        return QString();

    // Not created here: Database::open() makes the parent directory itself, and
    // duplicating that would mean two places to keep in step.
    return QDir(directory).absoluteFilePath(QStringLiteral("nestdrive.sqlite"));
}

QString thumbnailDirectory()
{
    const QString directory = cacheDirectory();
    if (directory.isEmpty())
        return QString();

    return QDir(directory).absoluteFilePath(QStringLiteral("thumbs"));
}

QString videoDirectory()
{
    const QString directory = cacheDirectory();
    if (directory.isEmpty())
        return QString();

    return QDir(directory).absoluteFilePath(QStringLiteral("video"));
}

} // namespace paths
} // namespace app
