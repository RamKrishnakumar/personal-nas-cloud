#include "core/Notify/LinkAnnouncement.h"

#include "core/Remote/RemoteDiagnostics.h"

#include <QSet>
#include <QtTest>

/**
 * @file
 * @brief Coverage for whether the link gets emailed, and what the email says.
 *
 * The whole decision is a pure function, so every case below is reachable without a
 * mail server, a network or a window — which matters here more than usual, because
 * the failures are not crashes. They are an email that never arrives, or one that
 * arrives every single launch until the owner stops reading them. Neither shows up
 * in a log and both are indistinguishable from "the feature does not work".
 *
 * The request behind this named three scenarios: announce a changed public address,
 * announce the Tailscale link, and stay silent on local-network-only. The
 * implementation has one rule instead — announce when the externally reachable link
 * changes — so the tests here are mostly about proving that one rule really does
 * produce all three answers.
 */
class TestLinkAnnouncement : public QObject
{
    Q_OBJECT

private:
    /// A configured, running, public-link machine. Each test spoils one thing.
    static core::AnnouncementInputs ready();

private slots:
    // ── Refusals ──────────────────────────────────────────────────────────
    void staysSilentWhenSwitchedOff();
    void staysSilentWithNoRecipient();
    void staysSilentOnLocalNetworkOnly();
    void staysSilentWhileTheServerIsStopped();
    void staysSilentWithNoRemoteUrl();
    void staysSilentWhenNothingHasChanged();
    void givesADifferentReasonForEachRefusal();

    // ── Sending ───────────────────────────────────────────────────────────
    void announcesTheFirstLink();
    void announcesAChangedLink();
    void announcesAChangedAddressBehindAnUnchangedName();
    void ignoresAChangedAddressOnTheOverlay();

    // ── What it says ──────────────────────────────────────────────────────
    void putsTheLinkInTheBody();
    void namesTheNewAddressInTheSubjectWhenThatIsTheNews();
    void saysWhereTheAddressMovedFrom();
    void warnsThatPlainHttpIsReadable();
    void doesNotWarnAboutHttps();
    void explainsWhatATailnetLinkNeeds();
    void carriesBothLinksAndSaysWhatEachIsFor();
    void omitsTheDirectLinkWhenThereIsNoAddress();
};

core::AnnouncementInputs TestLinkAnnouncement::ready()
{
    core::AnnouncementInputs inputs;
    inputs.enabled       = true;
    inputs.recipient     = QStringLiteral("owner@example.com");
    inputs.method        = core::RemoteMethod::Public;
    inputs.url           = QStringLiteral("http://nestdrive.myddns.me:9090");
    inputs.publicAddress = QStringLiteral("117.247.30.50");
    inputs.directUrl     = QStringLiteral("http://117.247.30.50:9090");
    inputs.serverRunning = true;
    inputs.usesHttps     = false;
    return inputs;
}

// ── Refusals ────────────────────────────────────────────────────────────────

void TestLinkAnnouncement::staysSilentWhenSwitchedOff()
{
    core::AnnouncementInputs inputs = ready();
    inputs.enabled = false;

    QVERIFY(!core::planAnnouncement(inputs).send);
}

void TestLinkAnnouncement::staysSilentWithNoRecipient()
{
    core::AnnouncementInputs inputs = ready();
    inputs.recipient = QStringLiteral("   ");   // Whitespace is not an address.

    QVERIFY(!core::planAnnouncement(inputs).send);
}

void TestLinkAnnouncement::staysSilentOnLocalNetworkOnly()
{
    // The third scenario asked for, and it costs no branch of its own: this method
    // has no externally reachable URL, so there is nothing to announce.
    //
    // The URL is left populated on purpose. A stale one can survive a switch to
    // local-only — the window had a link a moment ago — and a check that looked only
    // at emptiness would mail a link the owner has just finished withdrawing.
    core::AnnouncementInputs inputs = ready();
    inputs.method = core::RemoteMethod::LanOnly;

    QVERIFY(!core::planAnnouncement(inputs).send);
}

void TestLinkAnnouncement::staysSilentWhileTheServerIsStopped()
{
    // A URL exists as soon as a hostname is configured, which is long before
    // anything answers on it. Mailing a link that refuses connections reads as "this
    // software is broken" rather than "press Start".
    core::AnnouncementInputs inputs = ready();
    inputs.serverRunning = false;

    QVERIFY(!core::planAnnouncement(inputs).send);
}

void TestLinkAnnouncement::staysSilentWithNoRemoteUrl()
{
    core::AnnouncementInputs inputs = ready();
    inputs.url.clear();

    QVERIFY(!core::planAnnouncement(inputs).send);
}

void TestLinkAnnouncement::staysSilentWhenNothingHasChanged()
{
    // The guard that decides whether this feature is useful or a nuisance. Without
    // it every launch sends the same message, the owner filters them, and the one
    // that actually matters is filtered with them.
    core::AnnouncementInputs inputs = ready();
    inputs.lastAnnouncedUrl     = inputs.url;
    inputs.lastAnnouncedAddress = inputs.publicAddress;

    QVERIFY(!core::planAnnouncement(inputs).send);
}

void TestLinkAnnouncement::givesADifferentReasonForEachRefusal()
{
    // "No email arrived" has half a dozen causes that look identical from outside,
    // so each refusal has to explain itself well enough to act on. Checked as a set
    // because the risk is two of them sharing a sentence, which no individual
    // assertion above would notice.
    QSet<QString> reasons;

    core::AnnouncementInputs off = ready();
    off.enabled = false;
    reasons << core::planAnnouncement(off).reason;

    core::AnnouncementInputs noRecipient = ready();
    noRecipient.recipient.clear();
    reasons << core::planAnnouncement(noRecipient).reason;

    core::AnnouncementInputs lan = ready();
    lan.method = core::RemoteMethod::LanOnly;
    reasons << core::planAnnouncement(lan).reason;

    core::AnnouncementInputs stopped = ready();
    stopped.serverRunning = false;
    reasons << core::planAnnouncement(stopped).reason;

    core::AnnouncementInputs noUrl = ready();
    noUrl.url.clear();
    reasons << core::planAnnouncement(noUrl).reason;

    core::AnnouncementInputs unchanged = ready();
    unchanged.lastAnnouncedUrl     = unchanged.url;
    unchanged.lastAnnouncedAddress = unchanged.publicAddress;
    reasons << core::planAnnouncement(unchanged).reason;

    QCOMPARE(reasons.size(), 6);

    for (const QString& reason : reasons)
        QVERIFY(!reason.trimmed().isEmpty());
}

// ── Sending ─────────────────────────────────────────────────────────────────

void TestLinkAnnouncement::announcesTheFirstLink()
{
    const core::Announcement planned = core::planAnnouncement(ready());

    QVERIFY(planned.send);
    QVERIFY(!planned.subject.trimmed().isEmpty());
    QVERIFY(!planned.body.trimmed().isEmpty());
}

void TestLinkAnnouncement::announcesAChangedLink()
{
    core::AnnouncementInputs inputs = ready();
    inputs.lastAnnouncedUrl     = QStringLiteral("http://old.myddns.me:9090");
    inputs.lastAnnouncedAddress = inputs.publicAddress;

    QVERIFY(core::planAnnouncement(inputs).send);
}

void TestLinkAnnouncement::announcesAChangedAddressBehindAnUnchangedName()
{
    // Scenario 1, and the case a URL comparison alone would miss entirely.
    //
    // With a hostname configured the URL never moves when the provider reassigns the
    // address — that is what the hostname is for. So watching only the URL would mean
    // the owner is never told their address changed, which is the opposite of what
    // was asked for. This address really did move, between two sessions of working on
    // this, which is how the requirement arose.
    core::AnnouncementInputs inputs = ready();
    inputs.lastAnnouncedUrl     = inputs.url;              // identical
    inputs.lastAnnouncedAddress = QStringLiteral("117.247.31.59");

    const core::Announcement planned = core::planAnnouncement(inputs);

    QVERIFY(planned.send);
    QVERIFY2(planned.body.contains(QStringLiteral("117.247.30.50")),
             qPrintable(planned.body));
}

void TestLinkAnnouncement::ignoresAChangedAddressOnTheOverlay()
{
    // The deliberate asymmetry. A tailnet address is allocated by the daemon and is
    // not something the owner acts on, so treating a change in it as news would mean
    // an email every time it was reassigned — for a link that did not change.
    core::AnnouncementInputs inputs = ready();
    inputs.method               = core::RemoteMethod::Tailscale;
    inputs.url                  = QStringLiteral("https://host.tailfb475a.ts.net:9090");
    inputs.usesHttps            = true;
    inputs.lastAnnouncedUrl     = inputs.url;
    inputs.publicAddress        = QStringLiteral("100.120.103.3");
    inputs.lastAnnouncedAddress = QStringLiteral("100.120.103.9");

    QVERIFY(!core::planAnnouncement(inputs).send);
}

// ── What it says ────────────────────────────────────────────────────────────

void TestLinkAnnouncement::putsTheLinkInTheBody()
{
    // The only thing in the message that genuinely has to be there.
    const core::Announcement planned = core::planAnnouncement(ready());

    QVERIFY2(planned.body.contains(QStringLiteral("http://nestdrive.myddns.me:9090")),
             qPrintable(planned.body));
}

void TestLinkAnnouncement::namesTheNewAddressInTheSubjectWhenThatIsTheNews()
{
    // Read on a phone, in a list of subjects. When the address is the entire message
    // it belongs where it can be seen without opening anything.
    core::AnnouncementInputs inputs = ready();
    inputs.lastAnnouncedUrl     = inputs.url;
    inputs.lastAnnouncedAddress = QStringLiteral("117.247.31.59");

    const core::Announcement planned = core::planAnnouncement(inputs);

    QVERIFY2(planned.subject.contains(QStringLiteral("117.247.30.50")),
             qPrintable(planned.subject));
}

void TestLinkAnnouncement::saysWhereTheAddressMovedFrom()
{
    core::AnnouncementInputs inputs = ready();
    inputs.lastAnnouncedUrl     = inputs.url;
    inputs.lastAnnouncedAddress = QStringLiteral("117.247.31.59");

    const core::Announcement planned = core::planAnnouncement(inputs);

    QVERIFY2(planned.body.contains(QStringLiteral("117.247.31.59")),
             qPrintable(planned.body));
}

void TestLinkAnnouncement::warnsThatPlainHttpIsReadable()
{
    // The email is the moment the link gets used, so it is the right moment to say
    // that this one carries the password in clear text.
    const core::Announcement planned = core::planAnnouncement(ready());

    QVERIFY2(planned.body.contains(QStringLiteral("HTTP")),
             qPrintable(planned.body));
}

void TestLinkAnnouncement::doesNotWarnAboutHttps()
{
    // The other half. A warning on a link that does not deserve one teaches the
    // owner to ignore the warning.
    core::AnnouncementInputs inputs = ready();
    inputs.usesHttps = true;
    inputs.url       = QStringLiteral("https://nestdrive.myddns.me:9090");

    const core::Announcement planned = core::planAnnouncement(inputs);

    QVERIFY(planned.send);
    QVERIFY2(!planned.body.contains(QStringLiteral("plain HTTP")),
             qPrintable(planned.body));
}

void TestLinkAnnouncement::explainsWhatATailnetLinkNeeds()
{
    // A .ts.net link opens for nobody who is not signed into the same tailnet, and
    // sending one with no explanation produces "your link is broken". The wording is
    // shared with the window and the dialog rather than written again here, so the
    // three cannot drift into contradicting each other; this checks the sharing
    // actually happens.
    core::AnnouncementInputs inputs = ready();
    inputs.method    = core::RemoteMethod::Tailscale;
    inputs.url       = QStringLiteral("https://host.tailfb475a.ts.net:9090");
    inputs.usesHttps = true;

    const core::Announcement planned = core::planAnnouncement(inputs);

    QVERIFY(planned.send);
    QVERIFY2(planned.body.contains(core::tailscaleViewingRequirements()),
             qPrintable(planned.body));
}

void TestLinkAnnouncement::carriesBothLinksAndSaysWhatEachIsFor()
{
    // Asked for directly: the bare-address link beside the hostname one, in the email
    // as well as in the window. The reason both are wanted is that they fail in
    // opposite circumstances — and the hostname's failure is not hypothetical here,
    // having sat eleven days stale on this project's own connection while the window
    // offered it as the only link.
    const core::Announcement planned = core::planAnnouncement(ready());

    QVERIFY(planned.send);

    QVERIFY2(planned.body.contains(QStringLiteral("http://nestdrive.myddns.me:9090")),
             qPrintable(planned.body));
    QVERIFY2(planned.body.contains(QStringLiteral("http://117.247.30.50:9090")),
             qPrintable(planned.body));

    // Labelled, not merely present. Two bare URLs read as a mistake, and whichever one
    // the reader picked would be the wrong one half the time.
    QVERIFY2(planned.body.contains(QStringLiteral("name to keep"), Qt::CaseInsensitive),
             qPrintable(planned.body));
    QVERIFY2(planned.body.contains(QStringLiteral("address right now"),
                                   Qt::CaseInsensitive),
             qPrintable(planned.body));
}

void TestLinkAnnouncement::omitsTheDirectLinkWhenThereIsNoAddress()
{
    // The address service may not have answered yet, and on the Tailscale path there
    // is deliberately no such link at all. Neither is a reason to send an email with
    // an empty line where a URL should be.
    core::AnnouncementInputs inputs = ready();
    inputs.directUrl.clear();

    const core::Announcement planned = core::planAnnouncement(inputs);

    QVERIFY(planned.send);
    QVERIFY2(planned.body.contains(QStringLiteral("http://nestdrive.myddns.me:9090")),
             qPrintable(planned.body));
    QVERIFY2(!planned.body.contains(QStringLiteral("name to keep"), Qt::CaseInsensitive),
             qPrintable(planned.body));
}

QTEST_MAIN(TestLinkAnnouncement)
#include "tst_linkannouncement.moc"
