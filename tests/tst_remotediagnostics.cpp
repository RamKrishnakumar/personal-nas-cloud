#include "core/Remote/RemoteDiagnostics.h"

#include <QtTest>

using core::RemoteFacts;
using core::RemoteStage;

/**
 * @file
 * @brief Coverage for core::diagnoseRemoteAccess().
 *
 * Every one of these states used to produce the same outcome in the window — a
 * missing URL and nothing else — and they need six different things from the owner.
 * Arranging them on a real machine would mean uninstalling Tailscale, signing out,
 * turning MagicDNS off for a whole tailnet, and taking every other device offline;
 * the function is pure so that each is one assertion instead.
 *
 * The ordering assertions matter as much as the individual answers. The stages have
 * to be reported in the order they can be fixed in: telling somebody who is signed
 * out that their certificate is missing is true, useless, and sends them to the wrong
 * admin page.
 */
class TestRemoteDiagnostics : public QObject
{
    Q_OBJECT

private slots:
    void lanOnlyIsNotAFailure();
    void missingCliComesFirst();
    void anUnansweredStatusIsNotTheSameAsSignedOut();
    void aStoppedBackendIsItsOwnState();
    void signedOutIsReportedBeforeAnythingAboutCertificates();
    void magicDnsOffIsReportedWhenTheCliSaysSo();
    void magicDnsOffIsNotGuessedFromAnOlderCli();
    void aStoppedServerIsReportedBeforeTheCertificate();
    void aMissingCertificateDoesNotBlockAccess();
    void aWrongNameCertificateDoesBlockAccess();
    void anExpiringCertificateIsNotedButNotBlocking();
    void anOnlineNodeAloneIsNotReportedAsReady();
    void readyNeedsAPeerThatIsActuallyOnline();

    void tellsEnabledHttpsApartFromDisabled();
    void carriesHealthWarningsThroughEveryStage();

    void everyStageSaysSomething();

private:
    /** A fully working setup, which each test then breaks in exactly one way. */
    static RemoteFacts working()
    {
        RemoteFacts facts;
        facts.wantTailscale = true;
        facts.cliFound      = true;

        facts.status.answered        = true;
        facts.status.backendState    = QStringLiteral("Running");
        facts.status.dnsName         = QStringLiteral("nestdrive.tail1a2b3c.ts.net");
        facts.status.address         = QStringLiteral("100.101.102.103");
        facts.status.isOnline        = true;
        facts.status.magicDnsEnabled = true;
        facts.status.magicDnsSuffix  = QStringLiteral("tail1a2b3c.ts.net");
        facts.status.peerCount       = 2;
        facts.status.onlinePeerCount = 1;
        facts.status.certDomains     = { facts.status.dnsName };

        facts.certificateOnDisk       = true;
        facts.certificateCoversName   = true;
        facts.certificateExpiringSoon = false;

        facts.serverListening = true;
        return facts;
    }

    static RemoteStage stageOf(const RemoteFacts& facts)
    {
        return core::diagnoseRemoteAccess(facts).stage;
    }
};

void TestRemoteDiagnostics::lanOnlyIsNotAFailure()
{
    RemoteFacts facts = working();
    facts.wantTailscale = false;

    const core::RemoteDiagnosis diagnosis = core::diagnoseRemoteAccess(facts);

    QCOMPARE(diagnosis.stage, RemoteStage::NotConfigured);

    // Not blocking: nothing is broken, the owner chose this. A warning banner for a
    // deliberate choice teaches people to ignore the banner.
    QVERIFY(!diagnosis.blocking);
}

void TestRemoteDiagnostics::missingCliComesFirst()
{
    RemoteFacts facts = working();
    facts.cliFound = false;

    // Everything else is still "correct" in this fixture, including a valid
    // certificate — so this also proves the order: no later check can pre-empt the
    // one thing that has to be done first.
    QCOMPARE(stageOf(facts), RemoteStage::CliMissing);
    QVERIFY(core::diagnoseRemoteAccess(facts).blocking);
}

void TestRemoteDiagnostics::anUnansweredStatusIsNotTheSameAsSignedOut()
{
    // The binary is there and ran; the service behind it did not answer. On Windows
    // that is normally the service being stopped, and telling the owner to sign in
    // would send them to a login page that cannot help.
    RemoteFacts facts = working();
    facts.status = core::TailscaleStatus();   // answered == false

    QCOMPARE(stageOf(facts), RemoteStage::DaemonUnreachable);
}

void TestRemoteDiagnostics::aStoppedBackendIsItsOwnState()
{
    RemoteFacts facts = working();
    facts.status.backendState = QStringLiteral("Stopped");

    // Signed in, with a name, and switched off. "Sign in" would be wrong advice.
    QCOMPARE(stageOf(facts), RemoteStage::DaemonStopped);
}

void TestRemoteDiagnostics::signedOutIsReportedBeforeAnythingAboutCertificates()
{
    RemoteFacts facts = working();
    facts.status.backendState = QStringLiteral("NeedsLogin");
    facts.status.dnsName.clear();
    facts.certificateOnDisk = false;

    QCOMPARE(stageOf(facts), RemoteStage::SignedOut);

    // And a node with a name but a NeedsLogin backend is the same answer: the name
    // is left over from the last session.
    RemoteFacts named = working();
    named.status.backendState = QStringLiteral("NeedsLogin");
    QCOMPARE(stageOf(named), RemoteStage::SignedOut);
}

void TestRemoteDiagnostics::magicDnsOffIsReportedWhenTheCliSaysSo()
{
    RemoteFacts facts = working();
    facts.status.magicDnsEnabled = false;

    const core::RemoteDiagnosis diagnosis = core::diagnoseRemoteAccess(facts);

    QCOMPARE(diagnosis.stage, RemoteStage::MagicDnsDisabled);

    // Blocking, and this is the case the whole module was written for: the server is
    // listening, the certificate is valid, and the name in the URL resolves on no
    // device at all — so it fails everywhere except the machine it is running on,
    // with nothing in any log to show why.
    QVERIFY(diagnosis.blocking);
    QVERIFY(diagnosis.nextStep.contains(QLatin1String("admin/dns")));
}

void TestRemoteDiagnostics::magicDnsOffIsNotGuessedFromAnOlderCli()
{
    // A CLI from before CurrentTailnet existed reports neither field, so both read as
    // absent. Treating that as "MagicDNS is off" would accuse a tailnet that was
    // configured correctly, and send the owner to toggle a setting that was already
    // on. The empty suffix is what distinguishes "not reported" from "reported off".
    RemoteFacts facts = working();
    facts.status.magicDnsEnabled = false;
    facts.status.magicDnsSuffix.clear();

    QCOMPARE(stageOf(facts), RemoteStage::Ready);
}

void TestRemoteDiagnostics::aStoppedServerIsReportedBeforeTheCertificate()
{
    RemoteFacts facts = working();
    facts.serverListening   = false;
    facts.certificateOnDisk = false;

    // "Press Start Server" is both the shorter and the truer answer. The certificate
    // is obtained independently of the server running, so reporting it first would
    // hand over an admin page when the fix is one button.
    QCOMPARE(stageOf(facts), RemoteStage::ServerStopped);
}

void TestRemoteDiagnostics::aMissingCertificateDoesNotBlockAccess()
{
    RemoteFacts facts = working();
    facts.certificateOnDisk     = false;
    facts.certificateCoversName = false;

    const core::RemoteDiagnosis diagnosis = core::diagnoseRemoteAccess(facts);

    QCOMPARE(diagnosis.stage, RemoteStage::CertificateMissing);

    // Reachable, and encrypted by Tailscale itself — it just has no padlock. Calling
    // that a failure would overstate it.
    QVERIFY(!diagnosis.blocking);
}

void TestRemoteDiagnostics::aWrongNameCertificateDoesBlockAccess()
{
    RemoteFacts facts = working();
    facts.certificateCoversName = false;

    const core::RemoteDiagnosis diagnosis = core::diagnoseRemoteAccess(facts);

    QCOMPARE(diagnosis.stage, RemoteStage::CertificateWrongName);

    // Worse than having none: a name mismatch is a full-page interstitial that most
    // people will not click through, and some iOS apps refuse outright.
    QVERIFY(diagnosis.blocking);

    // And it names the name, because the owner has no other way to tell which of
    // their certificates is being complained about.
    QVERIFY(diagnosis.detail.contains(facts.status.dnsName));
}

void TestRemoteDiagnostics::anExpiringCertificateIsNotedButNotBlocking()
{
    RemoteFacts facts = working();
    facts.certificateExpiringSoon = true;

    const core::RemoteDiagnosis diagnosis = core::diagnoseRemoteAccess(facts);

    QCOMPARE(diagnosis.stage, RemoteStage::CertificateExpiring);
    QVERIFY(!diagnosis.blocking);
}

void TestRemoteDiagnostics::anOnlineNodeAloneIsNotReportedAsReady()
{
    // The claim this module exists to avoid making. Everything on this machine is
    // correct; nothing else is signed into the tailnet, so there is nothing that can
    // open the link — and the owner's actual complaint is almost always about the
    // other device.
    RemoteFacts facts = working();
    facts.status.peerCount       = 0;
    facts.status.onlinePeerCount = 0;

    const core::RemoteDiagnosis diagnosis = core::diagnoseRemoteAccess(facts);

    QCOMPARE(diagnosis.stage, RemoteStage::NoPeersOnline);
    QVERIFY(!diagnosis.blocking);          // Nothing here is broken.
    QVERIFY(!diagnosis.nextStep.isEmpty());
}

void TestRemoteDiagnostics::readyNeedsAPeerThatIsActuallyOnline()
{
    // Two peers on the tailnet and both switched off. Counting the total rather than
    // the online ones would report this as ready.
    RemoteFacts facts = working();
    facts.status.peerCount       = 2;
    facts.status.onlinePeerCount = 0;

    QCOMPARE(stageOf(facts), RemoteStage::NoPeersOnline);

    facts.status.onlinePeerCount = 1;
    QCOMPARE(stageOf(facts), RemoteStage::Ready);
}

void TestRemoteDiagnostics::tellsEnabledHttpsApartFromDisabled()
{
    // Two situations that used to produce the same sentence, and need opposite
    // advice. With certificates enabled there is nothing to do but wait; without
    // them, waiting is exactly the wrong thing — nothing will ever arrive.
    RemoteFacts enabled = working();
    enabled.certificateOnDisk     = false;
    enabled.certificateCoversName = false;

    const core::RemoteDiagnosis waiting = core::diagnoseRemoteAccess(enabled);
    QCOMPARE(waiting.stage, RemoteStage::CertificateMissing);
    QVERIFY(waiting.nextStep.contains(QLatin1String("Nothing to do")));

    RemoteFacts disabled = enabled;
    disabled.status.certDomains.clear();

    const core::RemoteDiagnosis blocked = core::diagnoseRemoteAccess(disabled);
    QCOMPARE(blocked.stage, RemoteStage::CertificateMissing);
    QVERIFY(blocked.nextStep.contains(QLatin1String("admin/dns")));
}

void TestRemoteDiagnostics::carriesHealthWarningsThroughEveryStage()
{
    const QStringList warnings{
        QStringLiteral("Tailscale failed to set the DNS configuration of your "
                       "device: Access is denied."),
    };

    // Including Ready, which is the whole reason these are a separate field rather
    // than a stage of their own: a node with one permanent warning would otherwise
    // never be able to report that it is working.
    RemoteFacts ready = working();
    ready.status.healthWarnings = warnings;

    const core::RemoteDiagnosis diagnosis = core::diagnoseRemoteAccess(ready);
    QCOMPARE(diagnosis.stage, RemoteStage::Ready);
    QCOMPARE(diagnosis.warnings, warnings);

    // And on a blocking stage too, where they are often the explanation for it.
    RemoteFacts signedOut = working();
    signedOut.status.healthWarnings = warnings;
    signedOut.status.dnsName.clear();

    const core::RemoteDiagnosis early = core::diagnoseRemoteAccess(signedOut);
    QCOMPARE(early.stage, RemoteStage::SignedOut);
    QCOMPARE(early.warnings, warnings);
}

void TestRemoteDiagnostics::everyStageSaysSomething()
{
    // A stage with an empty headline would show a blank status panel, which reads as
    // the application having failed to check rather than as an answer. nextStep is
    // allowed to be empty — Ready and CertificateExpiring have nothing to ask for —
    // but the first two are not.
    const auto check = [](const RemoteFacts& facts) {
        const core::RemoteDiagnosis diagnosis = core::diagnoseRemoteAccess(facts);

        QVERIFY2(!diagnosis.headline.isEmpty(),
                 qPrintable(core::remoteStageName(diagnosis.stage)));
        QVERIFY2(!diagnosis.detail.isEmpty(),
                 qPrintable(core::remoteStageName(diagnosis.stage)));
        QVERIFY2(!core::remoteStageName(diagnosis.stage).isEmpty(),
                 "a stage with no name would be unloggable");
    };

    RemoteFacts facts = working();
    check(facts);

    facts.wantTailscale = false;                       check(facts);
    facts = working(); facts.cliFound = false;         check(facts);
    facts = working(); facts.status.answered = false;  check(facts);

    facts = working();
    facts.status.backendState = QStringLiteral("Stopped");
    check(facts);

    facts = working();
    facts.status.dnsName.clear();
    check(facts);

    facts = working(); facts.status.magicDnsEnabled = false;  check(facts);
    facts = working(); facts.serverListening = false;         check(facts);
    facts = working(); facts.certificateOnDisk = false;       check(facts);
    facts = working(); facts.certificateCoversName = false;   check(facts);
    facts = working(); facts.certificateExpiringSoon = true;  check(facts);

    facts = working();
    facts.status.onlinePeerCount = 0;
    check(facts);

    facts.status.peerCount = 0;
    check(facts);
}

QTEST_MAIN(TestRemoteDiagnostics)
#include "tst_remotediagnostics.moc"
