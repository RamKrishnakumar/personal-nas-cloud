#include "core/Settings/SettingsDraft.h"

#include "core/AppConfig/AppConfig.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using core::RemoteMethod;
using core::SettingsDraft;
using core::SettingsField;
using core::SettingsProblem;

/**
 * @file
 * @brief Coverage for the Settings dialog's rules, without the dialog.
 *
 * The rules are the part worth testing and the dialog is not: a QWidget suite would
 * need a display on every runner, and what could go wrong here is a validation rule,
 * not a layout. The two most important are not about typing mistakes at all:
 *
 *   - The managed Tailscale certificate must never be allowed to point at the
 *     owner's certificate. NestDrive rewrites the file it names on every renewal, so
 *     accepting that would destroy a file it has no business touching — weeks later,
 *     unattended, from a timer.
 *   - DDNS credentials are all three or none. Two of three starts an updater that
 *     authenticates every five minutes and fails every time, and No-IP blocks
 *     accounts for exactly that.
 */
class TestSettingsDraft : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void acceptsAWorkingConfiguration();
    void reportsEveryProblemAtOnce();

    void requiresAStorageFolderThatExists();
    void rejectsAPortOutsideTheRange();
    void rejectsAManagedCertificateThatWouldOverwriteTheOwners();
    void rejectsTheSameFileForTheManagedPair();
    void rejectsAnUnreachableTailscalePath();
    void acceptsARelativePathItCannotJudgeYet();
    void requiresAllThreeDdnsFieldsOrNone();
    void requiresAHostnameForThePublicMethod();
    void rejectsAUrlInTheHostnameField();
    void rejectsTheDdnsKeyKeywordAsThePublicHostname();
    void acceptsTheDdnsKeyKeywordAsTheUpdateTarget();
    void requiresTheCertificateFilesWhenHttpsIsOn();
    void rejectsAnUnreasonableRenewalWindow();

    void ignoresHalfFilledEmailSettingsWhileSwitchedOff();
    void requiresARecipientWhenNotificationsAreOn();
    void rejectsSomethingThatIsNotAnEmailAddress();
    void requiresTheMailServerWhenNotificationsAreOn();
    void requiresAUsernameAndPasswordTogether();
    void acceptsAnEmptySenderMeaningTheUsername();
    void recognisesEmailAddresses();
    void roundTripsTheEmailSettings();

    void recognisesHostnames();
    void roundTripsThroughAppConfig();
    void roundTripsTheConnectionOverride();
    void autoDetectionIsStoredAsAnEmptyPath();
    void knowsWhichChangesNeedARestart();

private:
    /** A draft that passes, which each test then breaks in exactly one way. */
    SettingsDraft working() const
    {
        SettingsDraft draft;
        draft.nasRoot           = m_tmp->path();
        draft.port              = 9090;
        draft.method            = RemoteMethod::Auto;
        draft.autoDetectTailscale = true;
        draft.useTailscaleCert  = true;
        draft.tailscaleCertPath = QStringLiteral("tailscale-cert.pem");
        draft.tailscaleKeyPath  = QStringLiteral("tailscale-key.pem");
        draft.certRenewDays     = 14;
        draft.useHttps          = false;
        draft.certPath          = QStringLiteral("cert.pem");
        draft.keyPath           = QStringLiteral("key.pem");
        return draft;
    }

    static bool reports(const QList<SettingsProblem>& problems, SettingsField field)
    {
        for (const SettingsProblem& problem : problems) {
            if (problem.field == field)
                return true;
        }
        return false;
    }

    std::unique_ptr<QTemporaryDir> m_tmp;
};

void TestSettingsDraft::init()
{
    m_tmp = std::make_unique<QTemporaryDir>();
    QVERIFY(m_tmp->isValid());
}

void TestSettingsDraft::cleanup()
{
    m_tmp.reset();
}

void TestSettingsDraft::acceptsAWorkingConfiguration()
{
    const QList<SettingsProblem> problems = core::validateSettings(working());

    if (!problems.isEmpty())
        qWarning() << "unexpected:" << problems.first().message;

    QVERIFY(problems.isEmpty());
}

void TestSettingsDraft::reportsEveryProblemAtOnce()
{
    // All of them, not the first. A dialog that reports one error per press makes
    // the owner save four times to find out about four mistakes.
    SettingsDraft draft = working();
    draft.nasRoot = m_tmp->path() + QStringLiteral("/missing");
    draft.port    = 0;
    draft.certRenewDays = 400;

    const QList<SettingsProblem> problems = core::validateSettings(draft);

    QVERIFY(reports(problems, SettingsField::NasRoot));
    QVERIFY(reports(problems, SettingsField::Port));
    QVERIFY(reports(problems, SettingsField::CertRenewDays));
}

void TestSettingsDraft::requiresAStorageFolderThatExists()
{
    SettingsDraft empty = working();
    empty.nasRoot.clear();
    QVERIFY(reports(core::validateSettings(empty), SettingsField::NasRoot));

    SettingsDraft missing = working();
    missing.nasRoot = m_tmp->path() + QStringLiteral("/not-there");
    QVERIFY(reports(core::validateSettings(missing), SettingsField::NasRoot));

    // A file is not a folder, and serving one would leave the browser with an empty
    // listing rather than an error.
    const QString file = m_tmp->path() + QStringLiteral("/a-file");
    QFile handle(file);
    QVERIFY(handle.open(QIODevice::WriteOnly));
    handle.close();

    SettingsDraft notADirectory = working();
    notADirectory.nasRoot = file;
    QVERIFY(reports(core::validateSettings(notADirectory), SettingsField::NasRoot));
}

void TestSettingsDraft::rejectsAPortOutsideTheRange()
{
    for (const int port : { 0, -1, 65536, 100000 }) {
        SettingsDraft draft = working();
        draft.port = port;
        QVERIFY2(reports(core::validateSettings(draft), SettingsField::Port),
                 qPrintable(QStringLiteral("port %1 was accepted").arg(port)));
    }

    SettingsDraft valid = working();
    valid.port = 65535;
    QVERIFY(!reports(core::validateSettings(valid), SettingsField::Port));

#ifndef Q_OS_WIN
    // A real refusal rather than a style preference: binding below 1024 needs root
    // on macOS and Linux, and the failure otherwise arrives as a listen error saying
    // only "permission denied".
    SettingsDraft privileged = working();
    privileged.port = 443;
    QVERIFY(reports(core::validateSettings(privileged), SettingsField::Port));
#endif
}

void TestSettingsDraft::rejectsAManagedCertificateThatWouldOverwriteTheOwners()
{
    // The invariant the whole two-pairs-of-files design exists to hold. NestDrive
    // rewrites the managed pair whenever the certificate is renewed, so pointing it
    // at the owner's certificate would destroy a file obtained with win-acme — from
    // a timer, weeks later, with nobody watching.
    SettingsDraft certificate = working();
    certificate.tailscaleCertPath = certificate.certPath;
    QVERIFY(reports(core::validateSettings(certificate),
                    SettingsField::TailscaleCertPath));

    SettingsDraft key = working();
    key.tailscaleKeyPath = key.keyPath;
    QVERIFY(reports(core::validateSettings(key), SettingsField::TailscaleKeyPath));

    // Crossed over as well: the managed certificate named as the owner's key is the
    // same destruction with the files swapped.
    SettingsDraft crossed = working();
    crossed.tailscaleCertPath = crossed.keyPath;
    QVERIFY(reports(core::validateSettings(crossed),
                    SettingsField::TailscaleCertPath));
}

void TestSettingsDraft::rejectsTheSameFileForTheManagedPair()
{
    SettingsDraft draft = working();
    draft.tailscaleKeyPath = draft.tailscaleCertPath;

    QVERIFY(reports(core::validateSettings(draft), SettingsField::TailscaleKeyPath));
}

void TestSettingsDraft::rejectsAnUnreachableTailscalePath()
{
    SettingsDraft missing = working();
    missing.autoDetectTailscale = false;
    missing.tailscalePath = m_tmp->path() + QStringLiteral("/no-tailscale-here");
    QVERIFY(reports(core::validateSettings(missing), SettingsField::TailscalePath));

    SettingsDraft blank = working();
    blank.autoDetectTailscale = false;
    blank.tailscalePath.clear();
    QVERIFY(reports(core::validateSettings(blank), SettingsField::TailscalePath));

    // A bare name is rejected too. "tailscale" on its own would be resolved against
    // the working directory, which for a desktop launch is wherever the launcher
    // happened to be — so it would work once and then not.
    SettingsDraft bare = working();
    bare.autoDetectTailscale = false;
    bare.tailscalePath = QStringLiteral("tailscale");
    QVERIFY(reports(core::validateSettings(bare), SettingsField::TailscalePath));

    // And auto-detection means the field is not consulted at all.
    SettingsDraft automatic = working();
    automatic.autoDetectTailscale = true;
    automatic.tailscalePath = QStringLiteral("/nonsense");
    QVERIFY(!reports(core::validateSettings(automatic), SettingsField::TailscalePath));
}

void TestSettingsDraft::acceptsARelativePathItCannotJudgeYet()
{
    // The defaults are relative, and core::resolveTlsPath() decides later whether
    // they mean beside the executable or in the per-user directory. Judging them here
    // against the working directory would reject the one configuration that does
    // work.
    SettingsDraft draft = working();
    draft.useHttps = true;
    draft.certPath = QStringLiteral("cert.pem");
    draft.keyPath  = QStringLiteral("key.pem");

    const QList<SettingsProblem> problems = core::validateSettings(draft);
    QVERIFY(!reports(problems, SettingsField::CertPath));
    QVERIFY(!reports(problems, SettingsField::KeyPath));
}

void TestSettingsDraft::requiresAllThreeDdnsFieldsOrNone()
{
    SettingsDraft none = working();
    const QList<SettingsProblem> noneProblems = core::validateSettings(none);
    QVERIFY(!reports(noneProblems, SettingsField::DdnsHostname));
    QVERIFY(!reports(noneProblems, SettingsField::DdnsUsername));
    QVERIFY(!reports(noneProblems, SettingsField::DdnsPassword));

    // A hostname with no credentials: the updater would authenticate and fail every
    // five minutes, and No-IP blocks accounts for that.
    SettingsDraft hostnameOnly = working();
    hostnameOnly.ddnsHostname = QStringLiteral("mine.ddns.net");
    const QList<SettingsProblem> partial = core::validateSettings(hostnameOnly);
    QVERIFY(reports(partial, SettingsField::DdnsUsername));
    QVERIFY(reports(partial, SettingsField::DdnsPassword));

    SettingsDraft all = working();
    all.ddnsHostname = QStringLiteral("mine.ddns.net");
    all.ddnsUsername = QStringLiteral("someone");
    all.ddnsPassword = QStringLiteral("secret");

    const QList<SettingsProblem> complete = core::validateSettings(all);
    QVERIFY(!reports(complete, SettingsField::DdnsHostname));
    QVERIFY(!reports(complete, SettingsField::DdnsUsername));
    QVERIFY(!reports(complete, SettingsField::DdnsPassword));
}

void TestSettingsDraft::requiresAHostnameForThePublicMethod()
{
    // No certificate authority will issue for a bare address, so a public link
    // without a name is a link that warns on every visit.
    SettingsDraft draft = working();
    draft.method = RemoteMethod::Public;

    QVERIFY(reports(core::validateSettings(draft), SettingsField::DdnsHostname));
}

void TestSettingsDraft::rejectsAUrlInTheHostnameField()
{
    for (const QString& bad : { QStringLiteral("https://mine.ddns.net"),
                                QStringLiteral("mine.ddns.net:9090"),
                                QStringLiteral("mine.ddns.net/library"),
                                QStringLiteral("two names"),
                                QStringLiteral("-leading.dash.net") }) {
        SettingsDraft draft = working();
        draft.ddnsHostname = bad;
        draft.ddnsUsername = QStringLiteral("someone");
        draft.ddnsPassword = QStringLiteral("secret");

        QVERIFY2(reports(core::validateSettings(draft), SettingsField::DdnsHostname),
                 qPrintable(QStringLiteral("accepted %1").arg(bad)));
    }
}

void TestSettingsDraft::rejectsTheDdnsKeyKeywordAsThePublicHostname()
{
    // The mistake No-IP's own instructions lead you into, reported from a real
    // setup. Their DDNS Key page says to enter all.ddnskey.com as the hostname,
    // which is right for the update request and wrong for everything else: it is a
    // keyword meaning "every hostname this key covers", and the domain is No-IP's.
    //
    // Accepting it was silent and total. DDNS updates succeeded every five minutes,
    // the log was clean, and the published link pointed at somebody else's domain.
    for (const QString& spelling : { QStringLiteral("all.ddnskey.com"),
                                     QStringLiteral("ALL.DDNSKEY.COM"),
                                     QStringLiteral("All.DdnsKey.Com") }) {
        SettingsDraft draft = working();
        draft.ddnsHostname = spelling;
        draft.ddnsUsername = QStringLiteral("key-user");
        draft.ddnsPassword = QStringLiteral("key-secret");

        const QList<SettingsProblem> problems = core::validateSettings(draft);

        QVERIFY2(reports(problems, SettingsField::DdnsHostname),
                 qPrintable(QStringLiteral("accepted %1 as the public hostname")
                                .arg(spelling)));
    }
}

void TestSettingsDraft::acceptsTheDdnsKeyKeywordAsTheUpdateTarget()
{
    // The same string in the field it belongs in, which is the whole point of there
    // being two fields.
    SettingsDraft draft = working();
    draft.ddnsHostname       = QStringLiteral("nestdrive.ddns.net");
    draft.ddnsUpdateHostname = QStringLiteral("all.ddnskey.com");
    draft.ddnsUsername       = QStringLiteral("key-user");
    draft.ddnsPassword       = QStringLiteral("key-secret");

    const QList<SettingsProblem> problems = core::validateSettings(draft);
    QVERIFY(!reports(problems, SettingsField::DdnsHostname));
    QVERIFY(!reports(problems, SettingsField::DdnsUpdateHostname));

    // And a URL there is still refused, for the same reason it is above.
    SettingsDraft bad = draft;
    bad.ddnsUpdateHostname = QStringLiteral("https://all.ddnskey.com/");
    QVERIFY(reports(core::validateSettings(bad),
                    SettingsField::DdnsUpdateHostname));
}

void TestSettingsDraft::requiresTheCertificateFilesWhenHttpsIsOn()
{
    SettingsDraft draft = working();
    draft.useHttps = true;
    draft.certPath.clear();
    draft.keyPath.clear();

    const QList<SettingsProblem> problems = core::validateSettings(draft);
    QVERIFY(reports(problems, SettingsField::CertPath));
    QVERIFY(reports(problems, SettingsField::KeyPath));

    // An absolute path that is not there is a refusal, because the server would
    // refuse to start on it — strictly, by design, since the owner asked for HTTPS.
    SettingsDraft absolute = working();
    absolute.useHttps = true;
    absolute.certPath = m_tmp->path() + QStringLiteral("/nowhere.pem");
    absolute.keyPath  = m_tmp->path() + QStringLiteral("/nowhere.key");
    QVERIFY(reports(core::validateSettings(absolute), SettingsField::CertPath));

    // And with HTTPS off they are not consulted at all.
    SettingsDraft off = working();
    off.useHttps = false;
    off.certPath.clear();
    QVERIFY(!reports(core::validateSettings(off), SettingsField::CertPath));
}

void TestSettingsDraft::rejectsAnUnreasonableRenewalWindow()
{
    for (const int days : { 0, -5, 90, 365 }) {
        SettingsDraft draft = working();
        draft.certRenewDays = days;
        QVERIFY2(reports(core::validateSettings(draft),
                         SettingsField::CertRenewDays),
                 qPrintable(QStringLiteral("%1 days was accepted").arg(days)));
    }
}

// ── Email notifications ─────────────────────────────────────────────────────

void TestSettingsDraft::ignoresHalfFilledEmailSettingsWhileSwitchedOff()
{
    // Somebody part-way through setting this up. Refusing to save it would mean they
    // cannot close the dialog without losing everything they have typed, which is a
    // worse outcome than storing settings that are not yet in use.
    SettingsDraft draft = working();
    draft.emailNotifications = false;
    draft.emailRecipient     = QStringLiteral("not-an-address");
    draft.smtpHost.clear();
    draft.smtpUsername       = QStringLiteral("someone");
    draft.smtpPassword.clear();

    QVERIFY(core::validateSettings(draft).isEmpty());
}

void TestSettingsDraft::requiresARecipientWhenNotificationsAreOn()
{
    SettingsDraft draft = working();
    draft.emailNotifications = true;
    draft.smtpHost           = QStringLiteral("smtp.example.com");
    draft.smtpUsername       = QStringLiteral("owner@example.com");
    draft.smtpPassword       = QStringLiteral("app-password");
    draft.emailRecipient.clear();

    QVERIFY(reports(core::validateSettings(draft),
                    SettingsField::EmailRecipient));
}

void TestSettingsDraft::rejectsSomethingThatIsNotAnEmailAddress()
{
    SettingsDraft draft = working();
    draft.emailNotifications = true;
    draft.smtpHost           = QStringLiteral("smtp.example.com");
    draft.smtpUsername       = QStringLiteral("owner@example.com");
    draft.smtpPassword       = QStringLiteral("app-password");

    // A hostname typed into the address box, which is the likely slip given the box
    // directly above it on the previous tab asks for exactly that.
    draft.emailRecipient = QStringLiteral("nestdrive.myddns.me");

    QVERIFY(reports(core::validateSettings(draft),
                    SettingsField::EmailRecipient));
}

void TestSettingsDraft::requiresTheMailServerWhenNotificationsAreOn()
{
    SettingsDraft draft = working();
    draft.emailNotifications = true;
    draft.emailRecipient     = QStringLiteral("owner@example.com");
    draft.smtpUsername       = QStringLiteral("owner@example.com");
    draft.smtpPassword       = QStringLiteral("app-password");
    draft.smtpHost.clear();

    QVERIFY(reports(core::validateSettings(draft), SettingsField::SmtpHost));
}

void TestSettingsDraft::requiresAUsernameAndPasswordTogether()
{
    // Either alone is refused by the server with a message that names neither field,
    // so it is worth catching here. A password pasted in with the username forgotten
    // is the likelier half.
    SettingsDraft base = working();
    base.emailNotifications = true;
    base.emailRecipient     = QStringLiteral("owner@example.com");
    base.smtpHost           = QStringLiteral("smtp.example.com");

    SettingsDraft passwordOnly = base;
    passwordOnly.smtpPassword = QStringLiteral("app-password");
    QVERIFY(reports(core::validateSettings(passwordOnly),
                    SettingsField::SmtpUsername));

    SettingsDraft usernameOnly = base;
    usernameOnly.smtpUsername = QStringLiteral("owner@example.com");
    QVERIFY(reports(core::validateSettings(usernameOnly),
                    SettingsField::SmtpPassword));
}

void TestSettingsDraft::acceptsAnEmptySenderMeaningTheUsername()
{
    // The common case, and it must not be an error: for an ordinary mailbox the From
    // address and the username are the same, so asking for both would be asking the
    // same question twice.
    SettingsDraft draft = working();
    draft.emailNotifications = true;
    draft.emailRecipient     = QStringLiteral("owner@example.com");
    draft.smtpHost           = QStringLiteral("smtp.example.com");
    draft.smtpUsername       = QStringLiteral("owner@example.com");
    draft.smtpPassword       = QStringLiteral("app-password");
    draft.emailSender.clear();

    const QList<SettingsProblem> problems = core::validateSettings(draft);

    if (!problems.isEmpty())
        qWarning() << "unexpected:" << problems.first().message;

    QVERIFY(problems.isEmpty());
}

void TestSettingsDraft::recognisesEmailAddresses()
{
    for (const auto& address : { QStringLiteral("owner@example.com"),
                                 QStringLiteral("first.last+tag@sub.example.co.uk"),
                                 QStringLiteral("a@b.co") }) {
        QVERIFY2(core::looksLikeEmailAddress(address), qPrintable(address));
    }

    // The five things people actually type into an address box by mistake.
    for (const auto& text : { QStringLiteral(""),
                              QStringLiteral("owner"),
                              QStringLiteral("nestdrive.myddns.me"),
                              QStringLiteral("owner@localhost"),
                              QStringLiteral("two people@example.com") }) {
        QVERIFY2(!core::looksLikeEmailAddress(text), qPrintable(text));
    }
}

void TestSettingsDraft::roundTripsTheEmailSettings()
{
    // Through a real config file, because the password is the field most likely to
    // be mangled on the way — and a password that does not survive a save presents
    // as an authentication failure the owner cannot explain.
    const QString path = m_tmp->path() + QStringLiteral("/email.ini");

    SettingsDraft draft = working();
    draft.emailNotifications = true;
    draft.emailRecipient     = QStringLiteral("owner@example.com");
    draft.smtpHost           = QStringLiteral("smtp.gmail.com");
    draft.smtpPort           = 465;
    draft.smtpSecurity       = QStringLiteral("tls");
    draft.smtpUsername       = QStringLiteral("owner@example.com");
    draft.smtpPassword       = QStringLiteral("abcd efgh ijkl mnop ");
    draft.emailSender        = QStringLiteral("nas@example.com");

    {
        AppConfig config(path);
        draft.applyTo(config);
        QVERIFY(config.save());
    }

    AppConfig reopened(path);
    const SettingsDraft read = SettingsDraft::fromConfig(reopened);

    QCOMPARE(read.emailNotifications, true);
    QCOMPARE(read.emailRecipient, QStringLiteral("owner@example.com"));
    QCOMPARE(read.smtpHost, QStringLiteral("smtp.gmail.com"));
    QCOMPARE(read.smtpPort, 465);
    QCOMPARE(read.smtpSecurity, QStringLiteral("tls"));
    QCOMPARE(read.smtpUsername, QStringLiteral("owner@example.com"));
    QCOMPARE(read.emailSender, QStringLiteral("nas@example.com"));

    // The trailing space in particular. An app password is generated rather than
    // chosen, so the owner cannot know whether it ends in one — which makes silently
    // trimming it a failure with no possible diagnosis.
    QCOMPARE(read.smtpPassword, QStringLiteral("abcd efgh ijkl mnop "));
}

void TestSettingsDraft::recognisesHostnames()
{
    QVERIFY(core::looksLikeHostname(QStringLiteral("nestdrive.ddns.net")));
    QVERIFY(core::looksLikeHostname(QStringLiteral("a-b.c-d.example.co.uk")));
    QVERIFY(core::looksLikeHostname(QStringLiteral("nestdrive")));

    QVERIFY(!core::looksLikeHostname(QString()));
    QVERIFY(!core::looksLikeHostname(QStringLiteral("  ")));
    QVERIFY(!core::looksLikeHostname(QStringLiteral("http://x.net")));
    QVERIFY(!core::looksLikeHostname(QStringLiteral("x..net")));
    QVERIFY(!core::looksLikeHostname(QStringLiteral("x.net.")));
    QVERIFY(!core::looksLikeHostname(QStringLiteral("under_score.net")));
}

void TestSettingsDraft::roundTripsThroughAppConfig()
{
    // The whole point of the draft: read out, edited, written back, read again. A
    // field that survives the dialog and not the file looks to the owner exactly
    // like a field that was never saved.
    const QString path = m_tmp->path() + QStringLiteral("/config.ini");

    SettingsDraft draft = working();
    draft.port              = 8443;
    draft.method            = RemoteMethod::Tailscale;
    draft.autoDetectTailscale = false;
    draft.tailscalePath     = QDir::rootPath() + QStringLiteral("opt/tailscale");
    draft.useTailscaleCert  = false;
    draft.tailscaleCertPath = QStringLiteral("managed.pem");
    draft.tailscaleKeyPath  = QStringLiteral("managed.key");
    draft.certRenewDays     = 30;
    draft.ddnsHostname      = QStringLiteral("mine.ddns.net");
    draft.ddnsUpdateHostname = QStringLiteral("all.ddnskey.com");
    draft.ddnsUsername      = QStringLiteral("someone");
    draft.ddnsPassword      = QStringLiteral("secret");
    draft.useHttps          = true;
    draft.certPath          = QStringLiteral("own.pem");
    draft.keyPath           = QStringLiteral("own.key");
    draft.upnpPortForward   = true;

    {
        AppConfig config(path);
        draft.applyTo(config);
        QVERIFY(config.save());
    }

    const AppConfig reloaded(path);
    const SettingsDraft back = SettingsDraft::fromConfig(reloaded);

    QCOMPARE(back.nasRoot,             draft.nasRoot);
    QCOMPARE(back.port,                draft.port);
    QCOMPARE(int(back.method),         int(draft.method));
    QCOMPARE(back.autoDetectTailscale, draft.autoDetectTailscale);
    QCOMPARE(back.tailscalePath,       draft.tailscalePath);
    QCOMPARE(back.useTailscaleCert,    draft.useTailscaleCert);
    QCOMPARE(back.tailscaleCertPath,   draft.tailscaleCertPath);
    QCOMPARE(back.tailscaleKeyPath,    draft.tailscaleKeyPath);
    QCOMPARE(back.certRenewDays,       draft.certRenewDays);
    QCOMPARE(back.ddnsHostname,        draft.ddnsHostname);
    QCOMPARE(back.ddnsUpdateHostname,  draft.ddnsUpdateHostname);
    QCOMPARE(back.ddnsUsername,        draft.ddnsUsername);
    QCOMPARE(back.ddnsPassword,        draft.ddnsPassword);
    QCOMPARE(back.useHttps,            draft.useHttps);
    QCOMPARE(back.certPath,            draft.certPath);
    QCOMPARE(back.keyPath,             draft.keyPath);
    QCOMPARE(back.upnpPortForward,     draft.upnpPortForward);
}

void TestSettingsDraft::roundTripsTheConnectionOverride()
{
    // The one setting that unblocks the public link when the router will not report
    // its address over UPnP — and, until it was added to the draft, the one setting
    // reachable only by hand-editing a file an installed Windows build cannot write.
    const QString path = m_tmp->path() + QStringLiteral("/connection.ini");

    for (const auto type : { core::ConnectionType::Unknown,
                             core::ConnectionType::PublicIp,
                             core::ConnectionType::CarrierNat }) {
        SettingsDraft draft = working();
        draft.connectionType = type;

        AppConfig config(path);
        draft.applyTo(config);
        QVERIFY(config.save());

        QCOMPARE(int(SettingsDraft::fromConfig(config).connectionType), int(type));
    }

    // And it survives a reopen, which is the part that matters: the answer is the
    // owner's and detection only overwrites it when it reaches a conclusion of its
    // own.
    const AppConfig reloaded(path);
    QCOMPARE(int(SettingsDraft::fromConfig(reloaded).connectionType),
             int(core::ConnectionType::CarrierNat));
}

void TestSettingsDraft::autoDetectionIsStoredAsAnEmptyPath()
{
    // Which is how AppConfig has always read it. Writing the detected path instead
    // would freeze today's answer into the file, so a Tailscale update that moved its
    // binary would be reported as a misconfigured path.
    const QString path = m_tmp->path() + QStringLiteral("/auto.ini");

    SettingsDraft draft = working();
    draft.autoDetectTailscale = true;
    draft.tailscalePath = QStringLiteral("/usr/bin/tailscale");   // Stale leftover.

    AppConfig config(path);
    draft.applyTo(config);

    QVERIFY(config.tailscalePath().isEmpty());
    QVERIFY(SettingsDraft::fromConfig(config).autoDetectTailscale);
}

void TestSettingsDraft::knowsWhichChangesNeedARestart()
{
    const SettingsDraft before = working();

    // The port and the certificate are fixed for the lifetime of a listener, so a
    // dialog that accepted a new port and went on serving the old one would be
    // worse than one that says so.
    SettingsDraft port = before;
    port.port = 9191;
    QVERIFY(core::needsServerRestart(before, port));

    SettingsDraft https = before;
    https.useHttps = !before.useHttps;
    QVERIFY(core::needsServerRestart(before, https));

    SettingsDraft certificate = before;
    certificate.certPath = QStringLiteral("other.pem");
    QVERIFY(core::needsServerRestart(before, certificate));

    SettingsDraft managed = before;
    managed.tailscaleCertPath = QStringLiteral("other-managed.pem");
    QVERIFY(core::needsServerRestart(before, managed));

    // The router holds the storage root by reference, so this one applies on the
    // next request with nothing to restart. Asking the owner to drop every transfer
    // in progress for it would be a cost with no benefit.
    SettingsDraft root = before;
    root.nasRoot = QDir::rootPath();
    QVERIFY(!core::needsServerRestart(before, root));

    // Changing the method re-runs remote setup rather than the server.
    SettingsDraft method = before;
    method.method = RemoteMethod::LanOnly;
    QVERIFY(!core::needsServerRestart(before, method));

    QVERIFY(!core::needsServerRestart(before, before));
}

QTEST_MAIN(TestSettingsDraft)
#include "tst_settingsdraft.moc"
