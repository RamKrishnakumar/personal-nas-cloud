#include "core/Diagnostics/Logger.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMutexLocker>
#include <QTimer>

namespace core {

namespace {

/** Base name of the current file. Rotated predecessors get ".1", ".2" before it. */
const QString LogFileName = QStringLiteral("nestdrive.log");

/** Flushed early when the buffer reaches this, so memory cannot grow without end. */
constexpr qsizetype MaxPendingBytes = 64 * 1024;

/**
 * Whatever Qt had installed before us — in practice its default handler, which prints
 * to stderr and to the Windows debugger.
 *
 * Chained to rather than replaced, so running a development build from a terminal
 * still shows everything on the console. Taking that away would have traded one blind
 * configuration for another.
 */
QtMessageHandler g_previousHandler = nullptr;

/**
 * Guards against a message logged while a message is being logged.
 *
 * `QFile` reports its own failures through `qWarning`, so a disk filling up would
 * re-enter record(), block on a mutex this thread already holds, and hang the
 * application at the exact moment it was trying to explain itself. Per-thread rather
 * than global: two threads logging at once is ordinary and must not be suppressed.
 */
thread_local bool t_inHandler = false;

/** Whether this level justifies going to disk immediately. */
bool isUrgent(QtMsgType type)
{
    // Explicit rather than a comparison, because QtMsgType is not ordered by severity:
    // QtInfoMsg is 4, above QtCriticalMsg at 2. `type >= QtWarningMsg` reads
    // perfectly and is wrong, which is the kind of bug that survives review.
    return type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg;
}

void messageHandler(QtMsgType                 type,
                    const QMessageLogContext& context,
                    const QString&            message)
{
    QString location;

    // Only for the levels where it earns its place in the line. Requires
    // QT_MESSAGELOGCONTEXT, which CMakeLists defines for release builds too — Qt
    // omits file and line by default outside a debug build, and a release log with no
    // source location is missing the first thing anybody asks of it.
    if (isUrgent(type) && context.file != nullptr) {
        location = QStringLiteral("%1:%2")
                       .arg(QFileInfo(QString::fromUtf8(context.file)).fileName())
                       .arg(context.line);
    }

    Logger::instance().record(type, message, location);

    if (g_previousHandler != nullptr)
        g_previousHandler(type, context, message);
}

} // namespace

Logger& Logger::instance()
{
    // Function-local static: constructed on first use, after QCoreApplication exists,
    // and never destroyed before the last thread that might log into it has stopped.
    static Logger logger;
    return logger;
}

Logger::Logger(QObject* parent)
    : QObject(parent)
{
}

Logger::~Logger()
{
    flush();
}

bool Logger::start(const QString& directory, qint64 maxBytes, int keptFiles)
{
    // Collected under the lock and reported after it is released. Logging while
    // holding this mutex would deadlock the moment the handler is installed, because
    // QMutex is not recursive and record() locks it too — and a failure to open the
    // log file is exactly the condition that would want to log.
    QString openError;

    {
        QMutexLocker locker(&m_mutex);

        if (m_started)
            return m_file.isOpen();

        m_started   = true;
        m_directory = directory;
        m_maxBytes  = maxBytes;
        m_keptFiles = qMax(1, keptFiles);

        if (!directory.isEmpty()) {
            m_file.setFileName(QDir(directory).absoluteFilePath(LogFileName));

            // Append, so a restart continues the file rather than discarding the run
            // that preceded it — which on a crash loop is the run worth reading.
            if (!m_file.open(QIODevice::WriteOnly | QIODevice::Append)) {
                openError = QStringLiteral("%1: %2")
                                .arg(m_file.fileName(), m_file.errorString());
                m_file.setFileName(QString());
            }
        }

        if (m_file.isOpen()) {
            // A visible divider per run, because the single most common question
            // asked of this file is "where does the launch I just made begin".
            const QString banner =
                QStringLiteral("──── NestDrive %1 — session started %2 ────")
                    .arg(QCoreApplication::applicationVersion(),
                         QDateTime::currentDateTime().toString(Qt::ISODate));

            m_pending += banner.toUtf8() + '\n';
            writeLocked();

            m_flushTimer = new QTimer(this);
            m_flushTimer->setInterval(FlushIntervalMs);
            connect(m_flushTimer, &QTimer::timeout, this, &Logger::flush);
            m_flushTimer->start();
        }
    }

    // Installed even when the file could not be opened. The handler still chains to
    // the previous one and record() becomes a cheap no-op, which keeps the console
    // output of a development build identical either way.
    g_previousHandler = qInstallMessageHandler(messageHandler);

    if (!openError.isEmpty())
        qWarning().noquote() << "[Log] Could not open" << openError;

    QMutexLocker locker(&m_mutex);
    return m_file.isOpen();
}

void Logger::record(QtMsgType type, const QString& message, const QString& location)
{
    if (t_inHandler)
        return;

    if (!shouldRecord(type, detail()))
        return;

    const QString line =
        formatLogLine(type, message, QDateTime::currentDateTime(), location);

    t_inHandler = true;

    {
        QMutexLocker locker(&m_mutex);

        if (m_file.isOpen()) {
            m_pending += line.toUtf8() + '\n';

            if (isUrgent(type) || m_pending.size() >= MaxPendingBytes)
                writeLocked();
        }
    }

    t_inHandler = false;
}

void Logger::flush()
{
    QMutexLocker locker(&m_mutex);
    writeLocked();
}

void Logger::writeLocked()
{
    if (m_pending.isEmpty() || !m_file.isOpen())
        return;

    if (needsRotation(m_file.size(), m_pending.size(), m_maxBytes))
        rotateLocked();

    m_file.write(m_pending);
    m_file.flush();
    m_pending.clear();
}

void Logger::rotateLocked()
{
    const QString current = m_file.fileName();
    m_file.close();

    const auto rotatedName = [this](int index) {
        return QDir(m_directory)
            .absoluteFilePath(QStringLiteral("nestdrive.%1.log").arg(index));
    };

    // Oldest first, then each survivor one place further back, then the live file into
    // slot 1. Done in this order because the other one overwrites the file it is about
    // to need: renaming .1 to .2 before removing the old .2 fails on Windows, where
    // rename onto an existing name is an error rather than a replacement.
    QFile::remove(rotatedName(m_keptFiles - 1));

    for (int index = m_keptFiles - 2; index >= 1; --index)
        QFile::rename(rotatedName(index), rotatedName(index + 1));

    if (m_keptFiles > 1)
        QFile::rename(current, rotatedName(1));
    else
        QFile::remove(current);

    // Truncate rather than append: the rename left no file here, and if it failed —
    // which on Windows it can, with the old file still held open by something reading
    // it — then starting over is the only way to honour the size cap at all.
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        // Not reported through qWarning: that re-enters this class, and the
        // re-entrancy guard would drop it anyway. Nothing useful is left to do but
        // stop writing, which record() handles by checking isOpen().
        m_file.setFileName(QString());
    }
}

void Logger::setDetail(LogDetail detail)
{
    QMutexLocker locker(&m_mutex);
    m_detail = detail;
}

LogDetail Logger::detail() const
{
    QMutexLocker locker(&m_mutex);
    return m_detail;
}

QString Logger::filePath() const
{
    QMutexLocker locker(&m_mutex);
    return m_file.fileName();
}

QString Logger::directory() const
{
    QMutexLocker locker(&m_mutex);
    return m_directory;
}

QStringList Logger::tail(int maxLines) const
{
    if (maxLines <= 0)
        return {};

    QString path;
    {
        QMutexLocker locker(&m_mutex);

        // Under the lock so the read cannot interleave with a rotation, which would
        // otherwise show the viewer a file that had just been renamed out from under
        // it. const_cast is avoided by flushing through the public method below.
        path = m_file.fileName();
    }

    if (path.isEmpty())
        return {};

    // Anything buffered belongs in the view: the lines somebody opens the viewer to
    // read are the ones just written, and at a three-second interval those are
    // precisely the ones still in memory.
    const_cast<Logger*>(this)->flush();

    QMutexLocker locker(&m_mutex);

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    // Only the tail is read. 256 KiB comfortably holds far more than any sensible
    // maxLines and keeps the cost independent of the size cap.
    constexpr qint64 TailWindowBytes = 256 * 1024;

    const qint64 size  = file.size();
    const qint64 start = qMax<qint64>(0, size - TailWindowBytes);

    if (start > 0 && !file.seek(start))
        return {};

    const QByteArray window = file.readAll();
    file.close();

    QStringList lines = QString::fromUtf8(window).split(QLatin1Char('\n'),
                                                        Qt::SkipEmptyParts);

    // The first line of a seeked window is almost certainly cut in half, so it is
    // dropped rather than shown as a fragment somebody has to puzzle over.
    if (start > 0 && !lines.isEmpty())
        lines.removeFirst();

    if (lines.size() > maxLines)
        lines = lines.mid(lines.size() - maxLines);

    return lines;
}

} // namespace core
