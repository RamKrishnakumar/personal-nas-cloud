#pragma once

#include <QByteArray>
#include <QFile>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QStringList>

#include "core/Diagnostics/LogFormat.h"

class QTimer;

namespace core {

/**
 * @file Logger.h
 * @brief Writes Qt's message stream to a size-capped file.
 *
 * ### The problem this exists to solve
 *
 * Until this landed, NestDrive installed no message handler at all. On Windows a GUI
 * build sends `qDebug` to `OutputDebugString`, which goes nowhere a user can reach;
 * launched from Finder on macOS it goes to a stdout nobody is reading. So every
 * `qInfo` and `qWarning` in the codebase — and there are several hundred, many of
 * them written precisely because somebody would one day need them — was being
 * composed, formatted and discarded.
 *
 * The cost of that was not theoretical. `FileServer::start()` logs which TLS backend
 * Qt actually loaded, which is the single fact that explains a handshake failing on a
 * machine where the certificate, the key, the binding and the firewall are all
 * correct. It had been printing that answer on every server start, to nowhere, while
 * the same question was investigated twice from the outside.
 *
 * ### Why there is no queue and no writer thread
 *
 * Because `shouldRecord()` drops `qDebug` unless the owner asks for it, and nothing
 * above `qDebug` happens per request. The steady-state volume is a few lines a
 * minute, which a buffered file absorbs without measurable cost. An asynchronous
 * queue would add a thread, a bounded capacity, and a policy for which messages to
 * throw away when it fills — three things to get right in exchange for solving a
 * problem the level filter already solved. If per-request logging is ever wanted by
 * default, revisit this; until then it would be complexity without a cause.
 *
 * Writes are buffered and flushed on a timer, so an ordinary informational line costs
 * an append to a `QByteArray`. Anything at warning level or above flushes
 * immediately, on the reasoning that the lines worth having are the ones written just
 * before something stops working — and those are exactly the ones a buffer loses.
 *
 * ### Thread safety
 *
 * Required, not optional: the HTTP workers are separate threads and they call
 * `qWarning`. One mutex guards the buffer and the file. A thread-local re-entrancy
 * guard drops messages logged *by* the logger, which would otherwise deadlock.
 */
class Logger : public QObject
{
    Q_OBJECT

public:
    /** 2 MiB per file and three files, so the ceiling is 6 MiB. */
    static constexpr qint64 DefaultMaxBytes  = 2 * 1024 * 1024;
    static constexpr int    DefaultKeptFiles = 3;

    /** Buffered writes land within this long even if nothing else forces a flush. */
    static constexpr int FlushIntervalMs = 3'000;

    /**
     * @brief The one instance, which outlives everything that logs into it.
     *
     * A singleton because `qInstallMessageHandler` takes a plain function pointer with
     * nowhere to carry context, and because a logger that can be destroyed while
     * another thread is mid-message is a crash waiting for a busy moment.
     */
    static Logger& instance();

    /**
     * @brief Opens the file and installs the handler. Safe to call once.
     *
     * @param directory Normally app::paths::logDirectory(). An empty or unwritable
     *        one is not fatal: messages keep reaching the previous handler, so a
     *        development build still prints to the console and the application still
     *        starts. Refusing to run because logging failed would be a poor trade.
     * @return Whether the file was opened.
     */
    bool start(const QString& directory,
               qint64         maxBytes  = DefaultMaxBytes,
               int            keptFiles = DefaultKeptFiles);

    /** Writes anything buffered. Called on a timer, on warnings, and at shutdown. */
    void flush();

    void      setDetail(LogDetail detail);
    LogDetail detail() const;

    /** Absolute path of the file being written, or empty when start() failed. */
    QString filePath() const;

    /** Directory holding the current file and its rotated predecessors. */
    QString directory() const;

    /**
     * @brief The last @p maxLines lines, newest last.
     *
     * Reads only the tail of the file rather than the whole thing, so the in-app
     * viewer's memory cost stays bounded by this argument and not by the size cap.
     * That matters less at 2 MiB than it would at 200, but the viewer should not be
     * the reason the cap can never be raised.
     */
    QStringList tail(int maxLines) const;

    /** Receives one message. Called from any thread, via the installed handler. */
    void record(QtMsgType type, const QString& message, const QString& location);

private:
    explicit Logger(QObject* parent = nullptr);
    ~Logger() override;

    Q_DISABLE_COPY_MOVE(Logger)

    /** Renames the current file aside and opens a fresh one. Caller holds the mutex. */
    void rotateLocked();

    /** Appends to the file and clears the buffer. Caller holds the mutex. */
    void writeLocked();

    mutable QMutex m_mutex;

    QFile      m_file;
    QByteArray m_pending;
    QTimer*    m_flushTimer = nullptr;

    QString m_directory;
    qint64  m_maxBytes  = DefaultMaxBytes;
    int     m_keptFiles = DefaultKeptFiles;

    LogDetail m_detail = LogDetail::Normal;
    bool      m_started = false;
};

} // namespace core
