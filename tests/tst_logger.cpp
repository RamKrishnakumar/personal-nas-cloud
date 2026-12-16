#include "core/Diagnostics/LogFormat.h"
#include "core/Diagnostics/Logger.h"

#include <QtTest>

/**
 * @file
 * @brief Coverage for the sink: the file, the rotation, and the tail.
 *
 * The decisions are tested in tst_logformat. What is left here can only be checked
 * against a real file, and two of the three have platform-specific failure modes that
 * no amount of testing the decision would catch:
 *
 *   - rotation renames a file that is open, and on Windows renaming onto an existing
 *     name fails rather than replacing it — so the order of the three operations is
 *     load-bearing and only a real filesystem will say whether it is right
 *   - tail() seeks into the middle of the file, which produces a half-line that has
 *     to be dropped rather than shown
 *
 * The suite runs against one Logger, because there is one: it is a singleton, since
 * qInstallMessageHandler takes a plain function pointer with nowhere to carry context.
 * So start() happens once in initTestCase and the tests share it, which is also
 * closer to how it is actually used than a fresh instance per test would be.
 */
class TestLogger : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void writesAMessageToTheFile();
    void recordsTheSessionBanner();
    void dropsDebugAtNormalDetailAndKeepsItAtVerbose();
    void redactsOnTheWayToDisk();
    void flushesAWarningWithoutWaitingForTheTimer();
    void tailReturnsTheNewestLinesLast();
    void tailIsBoundedByItsArgument();
    void rotatesAndKeepsTheCeiling();

private:
    /** Everything currently in the live file. */
    QString contents() const;

    /** The test's own directory, which has to outlive the open file handle. */
    QTemporaryDir m_dir;
};

void TestLogger::initTestCase()
{
    QVERIFY2(m_dir.isValid(), qPrintable(m_dir.errorString()));

    // A small cap on purpose, so rotation can be reached by writing a few hundred
    // lines rather than two megabytes of them.
    QVERIFY(core::Logger::instance().start(m_dir.path(), /*maxBytes=*/4096,
                                           /*keptFiles=*/3));

    QCOMPARE(core::Logger::instance().directory(), m_dir.path());
    QVERIFY(core::Logger::instance().filePath().endsWith(QStringLiteral("nestdrive.log")));
}

void TestLogger::cleanupTestCase()
{
    core::Logger::instance().flush();
}

QString TestLogger::contents() const
{
    core::Logger::instance().flush();

    QFile file(core::Logger::instance().filePath());
    if (!file.open(QIODevice::ReadOnly))
        return {};

    return QString::fromUtf8(file.readAll());
}

void TestLogger::writesAMessageToTheFile()
{
    qInfo() << "[Test] a plain informational line";

    const QString text = contents();
    QVERIFY2(text.contains(QStringLiteral("a plain informational line")),
             qPrintable(text.right(400)));

    // The level tag, so the file can be grepped for problems rather than read.
    QVERIFY2(text.contains(QStringLiteral("INFO ")), qPrintable(text.right(400)));
}

void TestLogger::recordsTheSessionBanner()
{
    // The divider start() writes, which is the answer to "where does the launch I
    // just made begin" — the question this file gets asked more than any other.
    QVERIFY2(contents().contains(QStringLiteral("session started")),
             qPrintable(contents().left(400)));
}

void TestLogger::dropsDebugAtNormalDetailAndKeepsItAtVerbose()
{
    core::Logger::instance().setDetail(core::LogDetail::Normal);
    qDebug() << "[Test] debug-at-normal-should-not-appear";

    QVERIFY2(!contents().contains(QStringLiteral("debug-at-normal-should-not-appear")),
             qPrintable(contents().right(400)));

    core::Logger::instance().setDetail(core::LogDetail::Verbose);
    qDebug() << "[Test] debug-at-verbose-should-appear";

    QVERIFY2(contents().contains(QStringLiteral("debug-at-verbose-should-appear")),
             qPrintable(contents().right(400)));

    core::Logger::instance().setDetail(core::LogDetail::Normal);
}

void TestLogger::redactsOnTheWayToDisk()
{
    // End to end, because redaction applied anywhere other than on the line being
    // written is redaction a future caller can bypass. This is the assertion that
    // makes "Export Diagnostics" safe to offer at all.
    qWarning() << "[Test] connecting with password=should-never-be-written";

    const QString text = contents();
    QVERIFY2(!text.contains(QStringLiteral("should-never-be-written")),
             qPrintable(text.right(400)));
    QVERIFY2(text.contains(QStringLiteral("password=[redacted]")),
             qPrintable(text.right(400)));
}

void TestLogger::flushesAWarningWithoutWaitingForTheTimer()
{
    // Deliberately reads the file without calling flush() first, which is the whole
    // point: the lines most worth having are the ones written immediately before
    // something stops working, and a three-second buffer is exactly what loses them.
    qWarning() << "[Test] urgent-line-must-already-be-on-disk";

    QFile file(core::Logger::instance().filePath());
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QString text = QString::fromUtf8(file.readAll());

    QVERIFY2(text.contains(QStringLiteral("urgent-line-must-already-be-on-disk")),
             qPrintable(text.right(400)));
}

void TestLogger::tailReturnsTheNewestLinesLast()
{
    qInfo() << "[Test] tail-marker-one";
    qInfo() << "[Test] tail-marker-two";

    const QStringList lines = core::Logger::instance().tail(50);
    QVERIFY(!lines.isEmpty());

    // A plain search rather than QStringList::indexOf, which anchors: its
    // QRegularExpression overload looks for an *exact* match against the whole
    // string, so a substring pattern silently finds nothing.
    const auto lineContaining = [&lines](const QString& needle) {
        for (qsizetype index = 0; index < lines.size(); ++index) {
            if (lines.at(index).contains(needle))
                return index;
        }
        return qsizetype{-1};
    };

    const qsizetype first  = lineContaining(QStringLiteral("tail-marker-one"));
    const qsizetype second = lineContaining(QStringLiteral("tail-marker-two"));

    QVERIFY2(first >= 0 && second >= 0,
             qPrintable(lines.join(QStringLiteral(" | "))));

    // Newest last, which is the order a log is read in and the opposite of what a
    // naive "take the last N and reverse" would produce.
    QVERIFY2(second > first, qPrintable(lines.join(QStringLiteral(" | "))));

    // tail() flushes first, so a line written moments ago is in the view. At a
    // three-second interval those are precisely the lines somebody opened it to read.
    QVERIFY2(lines.last().contains(QStringLiteral("tail-marker-two")),
             qPrintable(lines.last()));
}

void TestLogger::tailIsBoundedByItsArgument()
{
    for (int index = 0; index < 20; ++index)
        qInfo() << "[Test] bounded" << index;

    QCOMPARE(core::Logger::instance().tail(5).size(), 5);
    QVERIFY(core::Logger::instance().tail(0).isEmpty());
    QVERIFY(core::Logger::instance().tail(-1).isEmpty());
}

void TestLogger::rotatesAndKeepsTheCeiling()
{
    // Enough to pass a 4 KiB cap several times over.
    for (int index = 0; index < 400; ++index)
        qInfo() << "[Test] rotation filler line number" << index
                << "with some padding to make it longer";

    core::Logger::instance().flush();

    const QDir directory(m_dir.path());

    // The first rotated file exists, which is what proves the rename happened at all
    // — on Windows renaming an open file is the operation most likely to fail here.
    QVERIFY2(directory.exists(QStringLiteral("nestdrive.1.log")),
             qPrintable(directory.entryList(QDir::Files).join(QStringLiteral(", "))));

    // Nothing beyond the kept count, so the ceiling is real rather than nominal.
    QVERIFY2(!directory.exists(QStringLiteral("nestdrive.3.log")),
             qPrintable(directory.entryList(QDir::Files).join(QStringLiteral(", "))));

    qint64 total = 0;
    for (const QFileInfo& info : directory.entryInfoList(QDir::Files))
        total += info.size();

    // Three files of 4 KiB each, with one buffer's worth of slack: the cap is checked
    // before a write, so the final write can carry the file slightly past it.
    QVERIFY2(total <= 3 * 4096 + 64 * 1024,
             qPrintable(QStringLiteral("total %1 bytes across %2")
                            .arg(total)
                            .arg(directory.entryList(QDir::Files)
                                     .join(QStringLiteral(", ")))));

    // And the live file is still being written after all that, which is the failure
    // mode worth naming: a rotation that cannot reopen leaves logging silently dead
    // for the rest of the session.
    qInfo() << "[Test] still-writing-after-rotation";
    QVERIFY2(contents().contains(QStringLiteral("still-writing-after-rotation")),
             qPrintable(contents().right(400)));
}

QTEST_MAIN(TestLogger)
#include "tst_logger.moc"
