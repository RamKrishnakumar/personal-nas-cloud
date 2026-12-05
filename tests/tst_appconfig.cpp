#include "core/AppConfig/AppConfig.h"

#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>
#include <QtTest>

#include <memory>

/**
 * @file
 * @brief Coverage for where AppConfig keeps its file, and how it migrates.
 *
 * ### Why this is worth testing at all
 *
 * The configuration file moved in v0.7, and a migration that loses settings is the
 * kind of defect that is only discovered by the person it happens to — their DDNS
 * credentials and storage folder are simply gone, and there is nothing in the
 * application to say so. The rules it has to hold are:
 *
 *   - An existing file in the new location always wins. Merging two files would
 *     leave no answer to "which value is in force".
 *   - A legacy file is imported whole, including keys with empty values, because an
 *     empty DDNS password is a deliberate state that means "updating is off".
 *   - Nothing is ever deleted, so a migration that goes wrong can be recovered from
 *     by hand.
 *
 * Every test uses an explicit path through the second constructor. The default one
 * reads the real per-user location, and a suite that wrote there would depend on —
 * and then damage — the settings of whoever ran it.
 */
class TestAppConfig : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void writesAStarterFileWhenThereIsNothing();
    void readsBackEverythingItWrites();
    void reportsAFailedSave();

    void importsALegacyFile();
    void importsEmptyValuesAsWell();
    void refusesToImportOverAnExistingFile();
    void importsNothingWhenThereIsNoLegacyFile();
    void leavesTheLegacyFileInPlace();
    void prefersTheFirstLegacyCandidate();
    void carriesForwardTheOldTlsSectionNames();

private:
    QString newPath()    const { return m_tmp->path() + QStringLiteral("/new/config.ini"); }
    QString legacyPath() const { return m_tmp->path() + QStringLiteral("/old/config.ini"); }
    QString otherPath()  const { return m_tmp->path() + QStringLiteral("/other/config.ini"); }

    /** Writes an INI file with @p lines, creating its directory. */
    void writeIni(const QString& path, const QStringList& lines) const
    {
        QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));

        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));

        QTextStream out(&file);
        for (const QString& line : lines)
            out << line << '\n';
    }

    std::unique_ptr<QTemporaryDir> m_tmp;
};

void TestAppConfig::init()
{
    m_tmp = std::make_unique<QTemporaryDir>();
    QVERIFY(m_tmp->isValid());

    // The new location's parent does not exist yet, which is the first-launch case:
    // QSettings will not create a missing directory, so anything that relies on it
    // existing would pass here and fail on a real first run.
    QVERIFY(QDir().mkpath(QFileInfo(newPath()).absolutePath()));
}

void TestAppConfig::cleanup()
{
    m_tmp.reset();
}

void TestAppConfig::writesAStarterFileWhenThereIsNothing()
{
    QVERIFY(!QFile::exists(newPath()));

    {
        const AppConfig config(newPath());
        QVERIFY(!config.isLoaded());          // It did not exist before this object.
        QCOMPARE(config.filePath(), newPath());
    }

    QVERIFY2(QFile::exists(newPath()),
             "first launch left no file for the owner to find or back up");

    // Complete rather than minimal. A file showing half the model invites the
    // conclusion that the other half is unsupported.
    const QSettings written(newPath(), QSettings::IniFormat);
    QVERIFY(written.contains(QStringLiteral("Server/port")));
    QVERIFY(written.contains(QStringLiteral("Remote/method")));
    QVERIFY(written.contains(QStringLiteral("Remote/tailscaleCertPath")));
    QVERIFY(written.contains(QStringLiteral("DDNS/hostname")));
}

void TestAppConfig::readsBackEverythingItWrites()
{
    // Every setter the Settings dialog can reach. A field the dialog shows and
    // cannot persist is worse than one it does not show: it looks as though it
    // worked.
    {
        AppConfig config(newPath());

        config.setNasRoot(QStringLiteral("/srv/library"));
        config.setServerPort(8443);
        config.setUseHttps(true);
        config.setCertPath(QStringLiteral("/etc/ssl/mine.pem"));
        config.setKeyPath(QStringLiteral("/etc/ssl/mine.key"));
        config.setRemoteMethod(QStringLiteral("tailscale"));
        config.setConnectionType(QStringLiteral("carrierNat"));
        config.setUseTailscaleCert(false);
        config.setTailscaleCertPath(QStringLiteral("ts.pem"));
        config.setTailscaleKeyPath(QStringLiteral("ts.key"));
        config.setTailscalePath(QStringLiteral("/usr/local/bin/tailscale"));
        config.setCertRenewDays(21);
        config.setUpnpPortForward(true);
        config.setDdnsHostname(QStringLiteral("nestdrive.ddns.net"));
        config.setDdnsUsername(QStringLiteral("someone"));
        config.setDdnsPassword(QStringLiteral("  spaces matter  "));

        QVERIFY(config.save());
    }

    const AppConfig reloaded(newPath());

    QCOMPARE(reloaded.nasRoot(),           QStringLiteral("/srv/library"));
    QCOMPARE(reloaded.serverPort(),        quint16(8443));
    QCOMPARE(reloaded.useHttps(),          true);
    QCOMPARE(reloaded.certPath(),          QStringLiteral("/etc/ssl/mine.pem"));
    QCOMPARE(reloaded.keyPath(),           QStringLiteral("/etc/ssl/mine.key"));
    QCOMPARE(reloaded.remoteMethod(),      QStringLiteral("tailscale"));
    QCOMPARE(reloaded.connectionType(),    QStringLiteral("carrierNat"));
    QCOMPARE(reloaded.useTailscaleCert(),  false);
    QCOMPARE(reloaded.tailscaleCertPath(), QStringLiteral("ts.pem"));
    QCOMPARE(reloaded.tailscaleKeyPath(),  QStringLiteral("ts.key"));
    QCOMPARE(reloaded.tailscalePath(),     QStringLiteral("/usr/local/bin/tailscale"));
    QCOMPARE(reloaded.certRenewDays(),     21);
    QCOMPARE(reloaded.upnpPortForward(),   true);
    QCOMPARE(reloaded.ddnsHostname(),      QStringLiteral("nestdrive.ddns.net"));
    QCOMPARE(reloaded.ddnsUsername(),      QStringLiteral("someone"));

    // Not trimmed. A trailing space is a legal password character, and removing one
    // silently would produce an authentication failure nobody could explain.
    QCOMPARE(reloaded.ddnsPassword(),      QStringLiteral("  spaces matter  "));
}

void TestAppConfig::reportsAFailedSave()
{
    // The silent failure that made every Windows install forget its settings: the
    // file lived under Program Files, QSettings could not write it, and nothing
    // looked at the result. A directory where the file should be is the portable way
    // to make the write fail.
    const QString blocked = m_tmp->path() + QStringLiteral("/blocked/config.ini");
    QVERIFY(QDir().mkpath(blocked));          // A directory, not a file.

    AppConfig config(blocked);
    config.setServerPort(1234);

    QVERIFY2(!config.save(),
             "save() reported success for a write that cannot have happened");
}

void TestAppConfig::importsALegacyFile()
{
    writeIni(legacyPath(), {
        QStringLiteral("[Server]"),
        QStringLiteral("port=7000"),
        QStringLiteral("nasRoot=/mnt/photos"),
        QStringLiteral("[DDNS]"),
        QStringLiteral("hostname=mine.ddns.net"),
        QStringLiteral("username=someone"),
        QStringLiteral("password=secret"),
    });

    QString importedFrom;
    QVERIFY(AppConfig::importLegacyConfig(newPath(), { legacyPath() }, &importedFrom));
    QCOMPARE(importedFrom, legacyPath());

    const AppConfig config(newPath());

    QCOMPARE(config.serverPort(),   quint16(7000));
    QCOMPARE(config.nasRoot(),      QStringLiteral("/mnt/photos"));
    QCOMPARE(config.ddnsHostname(), QStringLiteral("mine.ddns.net"));
    QCOMPARE(config.ddnsUsername(), QStringLiteral("someone"));
    QCOMPARE(config.ddnsPassword(), QStringLiteral("secret"));

    // isLoaded() has to be true: the file existed by the time the object opened it,
    // so the starter write must not have run and overwritten what was imported.
    QVERIFY(config.isLoaded());
}

void TestAppConfig::importsEmptyValuesAsWell()
{
    // An empty DDNS password is not an absent setting — it is the deliberate state
    // that means "do not run the updater". Dropping it on import would leave the
    // getter on its default, which is also empty, so this one happens to be
    // harmless; the same is not true of useHttps=false against a default that later
    // changes. Copying everything keeps the file a faithful record either way.
    writeIni(legacyPath(), {
        QStringLiteral("[Server]"),
        QStringLiteral("useHttps=false"),
        QStringLiteral("[Media]"),
        QStringLiteral("ffmpegPath="),
    });

    QVERIFY(AppConfig::importLegacyConfig(newPath(), { legacyPath() }));

    const QSettings imported(newPath(), QSettings::IniFormat);
    QVERIFY(imported.contains(QStringLiteral("Media/ffmpegPath")));
    QVERIFY(imported.contains(QStringLiteral("Server/useHttps")));
}

void TestAppConfig::refusesToImportOverAnExistingFile()
{
    writeIni(newPath(),    { QStringLiteral("[Server]"), QStringLiteral("port=1111") });
    writeIni(legacyPath(), { QStringLiteral("[Server]"), QStringLiteral("port=2222") });

    QString importedFrom;
    QVERIFY2(!AppConfig::importLegacyConfig(newPath(), { legacyPath() }, &importedFrom),
             "an import ran over settings that were already in the new location");

    QVERIFY(importedFrom.isEmpty());

    // The new location wins outright. Merging would mean a setting could be in force
    // from either file with nothing to say which.
    const AppConfig config(newPath());
    QCOMPARE(config.serverPort(), quint16(1111));
}

void TestAppConfig::importsNothingWhenThereIsNoLegacyFile()
{
    QString importedFrom;
    QVERIFY(!AppConfig::importLegacyConfig(newPath(), { legacyPath(), otherPath() },
                                           &importedFrom));
    QVERIFY(importedFrom.isEmpty());
    QVERIFY(!QFile::exists(newPath()));   // And it did not create an empty one.
}

void TestAppConfig::leavesTheLegacyFileInPlace()
{
    writeIni(legacyPath(), { QStringLiteral("[Server]"), QStringLiteral("port=7000") });

    QVERIFY(AppConfig::importLegacyConfig(newPath(), { legacyPath() }));

    // Never deleted. Quietly removing a file somebody has been hand-editing takes
    // away the only copy of settings this version might have failed to carry over.
    QVERIFY2(QFile::exists(legacyPath()),
             "the migration deleted the file it read from");
}

void TestAppConfig::prefersTheFirstLegacyCandidate()
{
    // The order is the order v0.6 searched in: beside the executable, then the
    // working directory. An install that had both must migrate the one it was
    // actually using.
    writeIni(legacyPath(), { QStringLiteral("[Server]"), QStringLiteral("port=3333") });
    writeIni(otherPath(),  { QStringLiteral("[Server]"), QStringLiteral("port=4444") });

    QString importedFrom;
    QVERIFY(AppConfig::importLegacyConfig(newPath(), { legacyPath(), otherPath() },
                                          &importedFrom));

    QCOMPARE(importedFrom, legacyPath());
    QCOMPARE(AppConfig(newPath()).serverPort(), quint16(3333));
}

void TestAppConfig::carriesForwardTheOldTlsSectionNames()
{
    // v0.5's config.ini.example documented a [TLS] section while the code has always
    // read Server/certPath, so anyone who followed the example had their paths
    // silently ignored. The key migration still has to run after the file migration,
    // or a config that went through both arrives with the old names intact.
    writeIni(legacyPath(), {
        QStringLiteral("[TLS]"),
        QStringLiteral("certificatePath=certs/server.crt"),
        QStringLiteral("privateKeyPath=certs/server.key"),
    });

    QVERIFY(AppConfig::importLegacyConfig(newPath(), { legacyPath() }));

    const AppConfig config(newPath());
    QCOMPARE(config.certPath(), QStringLiteral("certs/server.crt"));
    QCOMPARE(config.keyPath(),  QStringLiteral("certs/server.key"));
}

QTEST_MAIN(TestAppConfig)
#include "tst_appconfig.moc"
