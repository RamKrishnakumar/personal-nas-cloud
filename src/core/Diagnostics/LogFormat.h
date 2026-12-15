#pragma once

#include <QString>
#include <QtGlobal>

class QDateTime;

namespace core {

/**
 * @file LogFormat.h
 * @brief The decisions a log file is made of, separated from the file itself.
 *
 * Everything here is pure, and that is the whole point of the split. The sink in
 * Logger.h opens files, takes a mutex and runs a timer, none of which a test can
 * reason about — while the parts that are actually easy to get wrong are these:
 * which messages are kept, how a line is laid out, what must never appear in one,
 * and when the file has grown enough to roll over.
 */

/**
 * @brief How much the owner asked to be recorded.
 *
 * Not the build type, which is a different question and was the mistake worth
 * avoiding: a release build that cannot be made to say more is a release build nobody
 * can debug, and that is precisely the situation this whole subsystem exists to end.
 * The default is Normal everywhere, including development; Verbose is a switch.
 */
enum class LogDetail
{
    /** Warnings, errors and the state changes worth keeping. No per-request noise. */
    Normal,

    /** Everything, including qDebug. For reproducing a problem, not for living in. */
    Verbose,
};

/** Fixed-width tag, so the level column lines up and can be grepped. */
QString logLevelTag(QtMsgType type);

/**
 * @brief Whether @p type is kept at @p detail.
 *
 * The one rule that matters: `QtDebugMsg` is dropped unless Verbose is on. That is
 * what keeps an installed build from writing a line per HTTP request, which is the
 * only plausible source of real disk pressure here — and deciding it once, in a
 * function, is what makes an asynchronous queue with a message-dropping policy
 * unnecessary. Everything from `qInfo` upward is always kept.
 */
bool shouldRecord(QtMsgType type, LogDetail detail);

/**
 * @brief Removes credentials from @p text.
 *
 * A defence in depth rather than a fix for a known leak: nothing in NestDrive logs a
 * password today, and `DdnsUpdater::setCredentials()` is careful to say so. The
 * reason to have this anyway is that "Export Diagnostics" turns the log into a file
 * people attach to emails and paste into issue trackers, so a single careless
 * `qDebug() << request` added in a year's time would publish the owner's mail
 * password rather than merely recording it.
 *
 * The key name is deliberately left in place. "password=[redacted]" tells somebody
 * reading the log that a password was present and where, which is useful; removing
 * the whole token would hide the shape of the request as well as its secret.
 */
QString redactSecrets(QString text);

/**
 * @brief Lays out one line. Already redacted; never ends in a newline.
 *
 * @param when Passed in rather than read from the clock so the format can be
 *        asserted. A log whose timestamps cannot be ordered against the Windows event
 *        log is a log that cannot be used on the one occasion it is most wanted, so
 *        the format is fixed by a test rather than by whatever Qt's default is.
 * @param location File and line, which the handler supplies only for warnings and
 *        above. On an ordinary informational line it is noise; on the line before a
 *        crash it is the first thing anybody wants.
 */
QString formatLogLine(QtMsgType      type,
                      const QString& message,
                      const QDateTime& when,
                      const QString& location = QString());

/**
 * @brief Whether writing @p pendingBytes more would take the file past @p maxBytes.
 *
 * Returns false for an empty file whatever the sizes, which is not a detail: without
 * it, one message larger than the cap would roll the file over on every single write
 * and destroy the history it is supposed to be keeping.
 */
bool needsRotation(qint64 currentBytes, qint64 pendingBytes, qint64 maxBytes);

} // namespace core
