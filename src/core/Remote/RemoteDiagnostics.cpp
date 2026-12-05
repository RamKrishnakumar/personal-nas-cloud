#include "core/Remote/RemoteDiagnostics.h"

#include <QObject>

namespace core {

QString remoteStageName(RemoteStage stage)
{
    switch (stage) {
    case RemoteStage::NotConfigured:        return QStringLiteral("NotConfigured");
    case RemoteStage::CliMissing:           return QStringLiteral("CliMissing");
    case RemoteStage::DaemonUnreachable:    return QStringLiteral("DaemonUnreachable");
    case RemoteStage::DaemonStopped:        return QStringLiteral("DaemonStopped");
    case RemoteStage::SignedOut:            return QStringLiteral("SignedOut");
    case RemoteStage::MagicDnsDisabled:     return QStringLiteral("MagicDnsDisabled");
    case RemoteStage::ServerStopped:        return QStringLiteral("ServerStopped");
    case RemoteStage::CertificateMissing:   return QStringLiteral("CertificateMissing");
    case RemoteStage::CertificateWrongName: return QStringLiteral("CertificateWrongName");
    case RemoteStage::CertificateExpiring:  return QStringLiteral("CertificateExpiring");
    case RemoteStage::NoPeersOnline:        return QStringLiteral("NoPeersOnline");
    case RemoteStage::Ready:                break;
    }

    return QStringLiteral("Ready");
}

QString tailscaleViewingRequirements()
{
    return QObject::tr(
        "The device you are viewing from has to have Tailscale installed, be online, "
        "and be signed into this same Tailscale account. Nothing has to be forwarded "
        "on your router, and no exit node is involved — an exit node changes where "
        "that device's ordinary internet traffic goes and has no bearing on reaching "
        "this machine. This is not a public link: somebody who is not signed into "
        "your tailnet cannot open it at all, which is the point.");
}

namespace {

RemoteDiagnosis make(RemoteStage    stage,
                     bool           blocking,
                     const QString& headline,
                     const QString& detail,
                     const QString& nextStep = QString())
{
    RemoteDiagnosis diagnosis;
    diagnosis.stage    = stage;
    diagnosis.blocking = blocking;
    diagnosis.headline = headline;
    diagnosis.detail   = detail;
    diagnosis.nextStep = nextStep;
    return diagnosis;
}

} // namespace

RemoteDiagnosis diagnoseRemoteAccess(const RemoteFacts& facts)
{
    // Wraps make() so the node's health warnings are attached to whatever the stage
    // turns out to be — including Ready. Every return below goes through this, which
    // is why make() is not called directly.
    const auto report = [&facts](RemoteStage    stage,
                                 bool           blocking,
                                 const QString& headline,
                                 const QString& detail,
                                 const QString& nextStep = QString()) {
        RemoteDiagnosis diagnosis =
            make(stage, blocking, headline, detail, nextStep);
        diagnosis.warnings = facts.status.healthWarnings;
        return diagnosis;
    };

    if (!facts.wantTailscale) {
        return report(RemoteStage::NotConfigured, false,
                    QObject::tr("Remote access is off"),
                    QObject::tr("The library is served on this network only. "
                                "Nothing outside it can reach the server."),
                    QObject::tr("Choose Tailscale or Public link in Settings to "
                                "reach it from elsewhere."));
    }

    if (!facts.cliFound) {
        return report(RemoteStage::CliMissing, true,
                    QObject::tr("Tailscale is not installed"),
                    QObject::tr("NestDrive looks for the tailscale program beside "
                                "itself and then on PATH, and found neither."),
                    QObject::tr("Install Tailscale from tailscale.com/download, sign "
                                "in, then press Re-check. If it is installed "
                                "somewhere unusual, set the path in Settings."));
    }

    if (!facts.status.answered) {
        // The binary exists and ran. Something between it and the service did not
        // work, which on Windows is normally the service being stopped and on Linux
        // the user not being in a position to talk to the socket.
        return report(RemoteStage::DaemonUnreachable, true,
                    QObject::tr("Tailscale is not responding"),
                    QObject::tr("The tailscale program is installed but its "
                                "background service did not answer a status query."),
                    QObject::tr("Start Tailscale from the menu bar or system tray, "
                                "then press Re-check."));
    }

    if (facts.status.backendState == QLatin1String("Stopped")) {
        return report(RemoteStage::DaemonStopped, true,
                    QObject::tr("Tailscale is switched off"),
                    QObject::tr("This machine is signed in but its connection to the "
                                "tailnet is turned off, so it has no address on it."),
                    QObject::tr("Turn Tailscale on — from its own menu, or with "
                                "'tailscale up' — then press Re-check."));
    }

    if (facts.status.dnsName.isEmpty()
        || facts.status.backendState == QLatin1String("NeedsLogin")) {
        return report(RemoteStage::SignedOut, true,
                    QObject::tr("Tailscale is not signed in"),
                    QObject::tr("Without an account this machine has no name on a "
                                "tailnet, so there is no address to reach it at and "
                                "no certificate can be issued."),
                    QObject::tr("Sign in to Tailscale with the same account you use "
                                "on the devices you want to view from, then press "
                                "Re-check."));
    }

    // Only reported on positive evidence. A tailnet that reports no suffix at all is
    // an older CLI that does not carry CurrentTailnet, and blaming MagicDNS on the
    // strength of a field that was never populated would send the owner to change a
    // setting that was already correct.
    if (!facts.status.magicDnsEnabled && !facts.status.magicDnsSuffix.isEmpty()) {
        return report(RemoteStage::MagicDnsDisabled, true,
                    QObject::tr("MagicDNS is turned off for this tailnet"),
                    QObject::tr("The address below is a name, and with MagicDNS off "
                                "that name does not resolve on any of your devices. "
                                "The server is listening; the link simply cannot be "
                                "looked up — which is why it fails everywhere else "
                                "while working here."),
                    QObject::tr("Turn on MagicDNS, and HTTPS certificates with it, at "
                                "login.tailscale.com/admin/dns — then press Re-check."));
    }

    if (!facts.serverListening) {
        return report(RemoteStage::ServerStopped, true,
                    QObject::tr("The server is not running"),
                    QObject::tr("Tailscale is ready and this machine is reachable on "
                                "the tailnet, but nothing is listening for requests."),
                    QObject::tr("Press Start Server."));
    }

    if (!facts.certificateOnDisk) {
        // The daemon says outright which names it can be issued certificates for, so
        // the two cases are told apart rather than guessed at. An empty list means
        // HTTPS certificates have not been enabled for the tailnet, which used to be
        // discovered by requesting one and failing — making the owner's first
        // experience of automatic HTTPS an error message.
        const bool httpsEnabled = !facts.status.certDomains.isEmpty();

        // Not blocking either way. Tailscale encrypts the traffic between the two
        // devices itself, so plain HTTP over the overlay is not an exposure — it just
        // has no padlock, and some browsers withhold features from a page served
        // that way.
        return report(RemoteStage::CertificateMissing, false,
                    QObject::tr("Serving without a certificate yet"),
                    httpsEnabled
                        ? QObject::tr("HTTPS certificates are enabled for your "
                                      "tailnet, so one is on its way. The library is "
                                      "reachable over plain HTTP meanwhile — still "
                                      "encrypted end to end by Tailscale, just "
                                      "without a padlock in the browser.")
                        : QObject::tr("HTTPS certificates are not enabled for your "
                                      "tailnet, so none can be issued. The library is "
                                      "reachable over plain HTTP — still encrypted "
                                      "end to end by Tailscale, just without a "
                                      "padlock in the browser."),
                    httpsEnabled
                        ? QObject::tr("Nothing to do: NestDrive requests one by "
                                      "itself and switches over without a restart.")
                        : QObject::tr("Turn on HTTPS certificates for your tailnet at "
                                      "login.tailscale.com/admin/dns, then press "
                                      "Re-check."));
    }

    if (!facts.certificateCoversName) {
        // Worse than having none, and the reason this is blocking: a certificate for
        // the wrong name produces a full-page interstitial that most people will not
        // click through, and on iOS some apps refuse the connection outright with no
        // way to proceed.
        return report(RemoteStage::CertificateWrongName, true,
                    QObject::tr("The certificate is for a different name"),
                    QObject::tr("A certificate is installed but it does not cover %1, "
                                "so every browser will refuse it — which looks "
                                "exactly like the server being down.")
                        .arg(facts.status.dnsName),
                    QObject::tr("Press Re-check to request one for this name. If that "
                                "fails, the reason is shown below it."));
    }

    if (facts.certificateExpiringSoon) {
        return report(RemoteStage::CertificateExpiring, false,
                    QObject::tr("The certificate is close to expiry"),
                    QObject::tr("Renewal is attempted automatically while NestDrive "
                                "is running, and the new certificate is installed "
                                "without interrupting anything."),
                    QString());
    }

    if (facts.status.onlinePeerCount == 0) {
        // Everything on this machine is correct. Saying "ready" here would be the
        // claim this whole module exists to avoid: the local node being up says
        // nothing about any other device, and the owner's actual complaint is almost
        // always about the other device.
        return report(RemoteStage::NoPeersOnline, false,
                      facts.status.peerCount == 0
                        ? QObject::tr("Ready, but no other device is on this tailnet")
                        : QObject::tr("Ready, but no other device is online"),
                      facts.status.peerCount == 0
                        ? QObject::tr("This machine is set up correctly and serving "
                                      "HTTPS. There is nothing else signed into this "
                                      "tailnet yet, so there is nothing that can open "
                                      "the link.")
                        : QObject::tr("This machine is set up correctly and serving "
                                      "HTTPS. The %n other device(s) on this tailnet "
                                      "are all offline right now.",
                                      nullptr, facts.status.peerCount),
                    QObject::tr("Install Tailscale on the device you want to view "
                                "from and sign it into the same account."));
    }

    return report(RemoteStage::Ready, false,
                QObject::tr("Ready"),
                QObject::tr("Serving HTTPS on a name your devices will accept, with "
                            "%n other device(s) online on this tailnet.",
                            nullptr, facts.status.onlinePeerCount),
                QObject::tr("Open the address below on that device. If it does not "
                            "load, the cause is between the two machines rather than "
                            "here — a firewall on this one is the usual answer."));
}

} // namespace core
