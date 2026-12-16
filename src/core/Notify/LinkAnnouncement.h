#pragma once

#include "core/Remote/RemoteMethod.h"

#include <QString>

namespace core {

/**
 * @brief Everything deciding whether to email the link is a function of.
 *
 * Gathered into one struct for the same reason RemoteFacts is: the decision then
 * becomes a pure function, and every branch below is reachable in a test without a
 * mail server, a network or a window. The three bugs this file exists to prevent —
 * sending on every launch, sending for a link nobody outside can open, and going
 * silent when the address changes — are all decision bugs, not transport bugs.
 */
struct AnnouncementInputs
{
    /// Whether the owner asked for email at all. Off by default.
    bool enabled = false;

    /// Where to send. Empty is treated as "not configured", not as an error.
    QString recipient;

    RemoteMethod method = RemoteMethod::LanOnly;

    /**
     * The externally reachable URL, which is MainWindow::remoteUrl() — deliberately
     * *not* shareUrl().
     *
     * shareUrl() falls back to the address on this network, and that fallback is
     * right for the clipboard and wrong for an email: a 192.168.x link mailed to
     * somebody is unreachable from the one place email implies they are, which is
     * somewhere else. Empty here means there is nothing worth announcing, which is
     * what makes "local network only sends nothing" cost no code.
     */
    QString url;

    /**
     * The address the internet currently sees, for the public path only.
     *
     * Carried separately from the URL because the two move independently: with a
     * hostname in use the URL is stable while this changes underneath it, and that
     * change is precisely what the owner asked to be told about.
     */
    QString publicAddress;

    /**
     * @brief The same server reached by bare address, for the public path only.
     *
     * `http://117.192.33.76:9090`, built by core::directAddressUrl(). Sent alongside
     * the hostname link rather than instead of it, because the two fail in opposite
     * circumstances and between them cover the gap each leaves:
     *
     *   - the hostname link survives an address change and is the one worth keeping,
     *     but it is useless while a DDNS update is late, wrong, or — as happened here
     *     — silently not happening at all
     *   - this one always reaches the house right now, and is stale the moment the
     *     provider reassigns the address
     *
     * Always plain HTTP, since no certificate authority issues for a bare address.
     * Empty when there is no address or the method is not Public.
     */
    QString directUrl;

    /// What was last sent, persisted across restarts. Both empty on a fresh install.
    QString lastAnnouncedUrl;
    QString lastAnnouncedAddress;

    /**
     * Whether the server is actually listening.
     *
     * Checked because a URL exists as soon as a hostname is configured, long before
     * anything answers on it. Mailing a link that refuses connections is worse than
     * mailing nothing: it reads as "the software is broken" rather than "the server
     * is not started".
     */
    bool serverRunning = false;

    /// Whether the link is HTTPS. Governs a warning in the body, not the decision.
    bool usesHttps = false;
};

/**
 * @brief The decision, and the message if there is one.
 */
struct Announcement
{
    bool send = false;

    /**
     * Why, in both directions. Shown in Settings and written to the log, because
     * "no email arrived" otherwise has a dozen indistinguishable causes — switched
     * off, no recipient, server stopped, nothing changed — and the owner cannot tell
     * them apart from outside.
     */
    QString reason;

    QString subject;
    QString body;
};

/**
 * @brief Decides whether to send, and composes what to send.
 *
 * ### One rule, not three
 *
 * The request behind this named three cases: tell me when the public address changes,
 * tell me the Tailscale link, and stay quiet on local-network-only. Implemented as
 * three cases they would need three sets of conditions, three places to get the
 * de-duplication wrong, and a fourth answer the day a method is added.
 *
 * They collapse into one: **announce when the externally reachable link changes.**
 * Local-network-only then sends nothing because it has no externally reachable link,
 * not because a branch says so. A restart that produces the same link stays quiet
 * because the link did not change. And the public address is folded in as a second
 * thing that can change, which is the one place the three cases genuinely differ.
 *
 * ### Why the address is tracked as well as the URL
 *
 * On the public path with a hostname configured, the URL never changes when the
 * provider hands out a new address — that is the entire point of the hostname. So
 * watching the URL alone would mean the owner is never told, which is the opposite of
 * what was asked for. Watching the address alone would mean a hostname change went
 * unmentioned. Both are watched, and either moving is enough.
 */
Announcement planAnnouncement(const AnnouncementInputs& inputs);

} // namespace core
