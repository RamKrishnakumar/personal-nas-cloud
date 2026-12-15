#include "core/Notify/LinkAnnouncement.h"

#include "core/Remote/RemoteDiagnostics.h"

#include <QCoreApplication>
#include <QObject>

namespace core {
namespace {

/// Declined, with the reason kept. Never an error: all of these are ordinary states.
Announcement decline(const QString& reason)
{
    Announcement planned;
    planned.send   = false;
    planned.reason = reason;
    return planned;
}

/**
 * The part of the body that is the same whatever the method.
 *
 * Deliberately plain text and deliberately short. This is read on a phone, usually
 * while away from the machine, and the only thing that matters is the link.
 */
QString commonTail(const AnnouncementInputs& inputs)
{
    QString text;

    if (!inputs.usesHttps) {
        // Said in the email rather than only in the window, because this is the
        // moment the link gets used — and a link that carries a password in clear
        // text across the internet is worth one sentence at the point of use.
        text += QObject::tr(
            "\nNote: this link is plain HTTP, so the password used to sign in "
            "travels across the internet readable. Treat it as temporary.\n");
    }

    text += QObject::tr("\nSent by NestDrive on this machine. Nobody else can read "
                        "your files without signing in.\n");

    return text;
}

} // namespace

Announcement planAnnouncement(const AnnouncementInputs& inputs)
{
    // ── Ordered so the cheapest and most common refusals come first ──────────
    if (!inputs.enabled)
        return decline(QObject::tr("Email notifications are switched off."));

    if (inputs.recipient.trimmed().isEmpty())
        return decline(QObject::tr("No address to send to has been entered."));

    // Before the URL check, so that the reason names the method rather than the
    // symptom. "Local network only" explains itself; "there is no link" does not.
    if (inputs.method == RemoteMethod::LanOnly) {
        return decline(QObject::tr("Sharing is limited to this network, so there is "
                                   "no link that would work anywhere else."));
    }

    if (!inputs.serverRunning) {
        return decline(QObject::tr("The server is not running, so the link would "
                                   "not answer."));
    }

    if (inputs.url.trimmed().isEmpty()) {
        return decline(QObject::tr("Remote access is not available yet, so there is "
                                   "no link to send."));
    }

    // ── Has anything actually changed? ───────────────────────────────────────
    const bool urlMoved = inputs.url != inputs.lastAnnouncedUrl;

    // Only meaningful on the public path. On the overlay the address is stable and
    // allocated by Tailscale, so treating a change in it as news would mean an email
    // every time the daemon reassigned one.
    const bool addressMoved = inputs.method == RemoteMethod::Public
                              && !inputs.publicAddress.trimmed().isEmpty()
                              && inputs.publicAddress != inputs.lastAnnouncedAddress;

    if (!urlMoved && !addressMoved) {
        // The guard that makes this usable rather than infuriating. Without it every
        // launch sends the same mail, and the owner stops reading them — at which
        // point the one that matters is missed too.
        return decline(QObject::tr("The link has not changed since the last email."));
    }

    Announcement planned;
    planned.send = true;

    // ── Compose ──────────────────────────────────────────────────────────────
    const bool first = inputs.lastAnnouncedUrl.isEmpty()
                       && inputs.lastAnnouncedAddress.isEmpty();

    switch (inputs.method) {
    case RemoteMethod::Public:
        // The address goes in the subject when it is the thing that moved, because
        // that is the whole message and it should be legible without opening the
        // mail.
        planned.subject = urlMoved
                              ? QObject::tr("Your NestDrive link: %1").arg(inputs.url)
                              : QObject::tr("Your NestDrive address changed to %1")
                                    .arg(inputs.publicAddress);

        // Both links, each labelled with what it is for. Two unexplained URLs would
        // read as a mistake, and whichever one somebody picked would be the wrong one
        // half the time — they fail in opposite circumstances, which is the whole
        // reason for sending both.
        if (inputs.directUrl.trimmed().isEmpty()) {
            planned.body = QObject::tr("Your files are reachable at:\n\n    %1\n")
                               .arg(inputs.url);
        } else {
            planned.body = QObject::tr(
                                "Your files are reachable at:\n\n"
                                "    %1\n"
                                "        The name to keep. It follows your connection "
                                "when the address below changes.\n\n"
                                "    %2\n"
                                "        The address right now. Use this if the name "
                                "above does not work — it will, until your provider "
                                "hands out a new address.\n")
                               .arg(inputs.url, inputs.directUrl);
        }

        if (!inputs.publicAddress.trimmed().isEmpty()) {
            planned.body += QObject::tr("\nThis home connection's current address is "
                                        "%1.\n")
                                .arg(inputs.publicAddress);
        }

        if (addressMoved && !first) {
            planned.body += QObject::tr(
                "\nIt changed from %1. Providers reassign these without warning, "
                "which is why the first link above uses a name instead — the name "
                "follows the address, so it keeps working and is the one worth "
                "keeping.\n")
                    .arg(inputs.lastAnnouncedAddress.isEmpty()
                             ? QObject::tr("an address not recorded")
                             : inputs.lastAnnouncedAddress);
        }

        planned.body += QObject::tr("\nAnyone with this link can reach the sign-in "
                                    "page, so share it only with people who should "
                                    "have an account.\n");
        break;

    case RemoteMethod::Tailscale:
        planned.subject = QObject::tr("Your NestDrive link: %1").arg(inputs.url);

        planned.body = QObject::tr("Your files are reachable at:\n\n    %1\n")
                           .arg(inputs.url);

        // Reused rather than reworded. These are the three things people reliably get
        // wrong about this path, and having one wording for them means the window,
        // the dialog and this email cannot drift into contradicting each other.
        planned.body += QStringLiteral("\n") + tailscaleViewingRequirements()
                        + QStringLiteral("\n");
        break;

    case RemoteMethod::Auto:
    case RemoteMethod::LanOnly:
        // Unreachable: LanOnly returned above, and Auto resolves to one of the two
        // real methods before anything here runs. Handled rather than defaulted so
        // that adding a method produces a compiler warning here instead of a silent
        // email with an empty body.
        planned.subject = QObject::tr("Your NestDrive link: %1").arg(inputs.url);
        planned.body    = QObject::tr("Your files are reachable at:\n\n    %1\n")
                           .arg(inputs.url);
        break;
    }

    planned.body += commonTail(inputs);

    planned.reason = first
                         ? QObject::tr("First link to announce.")
                         : (urlMoved ? QObject::tr("The link changed.")
                                     : QObject::tr("The public address changed."));

    return planned;
}

} // namespace core
