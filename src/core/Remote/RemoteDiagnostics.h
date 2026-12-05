#pragma once

#include <QString>
#include <QStringList>

#include "core/Tls/Tailscale.h"

namespace core {

/**
 * @brief The furthest point remote access has got to, and what is stopping it.
 *
 * ### Why a stage rather than a boolean
 *
 * Before this existed the window had two answers: a MagicDNS URL, or nothing. Every
 * one of the states below produced the same nothing, and they need six different
 * things from the owner — install a program, start a service, sign in, change a
 * tailnet setting, press Start, or sign the *other* device in. "Remote access is not
 * available" sent people to search for which.
 *
 * The order of the enumerators is the order they are checked in, which is also the
 * order in which they have to be fixed: there is no use reporting a missing
 * certificate to somebody who has not signed in, because signing in is what makes
 * the certificate obtainable.
 */
enum class RemoteStage
{
    /** Remote access was not asked for. Not a problem; the LAN still works. */
    NotConfigured,

    /** No `tailscale` binary anywhere we look. */
    CliMissing,

    /** The binary runs but the background service did not answer. */
    DaemonUnreachable,

    /** Installed and running, but switched off for this machine. */
    DaemonStopped,

    /** The node is not signed into a tailnet, so it has no name. */
    SignedOut,

    /** The tailnet does not resolve MagicDNS names, so the URL resolves nowhere. */
    MagicDnsDisabled,

    /** Everything is in place but the server is not listening. */
    ServerStopped,

    /** No certificate yet. The library is reachable, over plain HTTP. */
    CertificateMissing,

    /** A certificate, but not for the name being served. Browsers will refuse it. */
    CertificateWrongName,

    /** Valid, and close enough to expiry to say so. */
    CertificateExpiring,

    /**
     * This node is reachable and nothing else on the tailnet is.
     *
     * Reported as its own stage because it is the one failure whose cause is not on
     * this machine at all, and the only one where everything local is correct.
     */
    NoPeersOnline,

    /** Serving HTTPS on a name a browser will accept, with a peer able to use it. */
    Ready,
};

/** Stable, untranslated name. For logs and for tests, which must not read the UI. */
QString remoteStageName(RemoteStage stage);

/**
 * @brief Everything the diagnosis is a function of.
 *
 * A plain struct of already-gathered facts, so diagnoseRemoteAccess() needs no
 * subprocess, no socket and no clock — which is what lets all twelve outcomes be
 * covered by a test rather than by trying to arrange them on a real machine.
 */
struct RemoteFacts
{
    /** Whether the Tailscale path is the one in use at all. */
    bool wantTailscale = false;

    /** Whether a runnable binary was found. */
    bool cliFound = false;

    /** The last answer from `tailscale status --json`. */
    TailscaleStatus status;

    bool certificateOnDisk      = false;
    bool certificateCoversName  = false;
    bool certificateExpiringSoon = false;

    bool serverListening = false;
};

/**
 * @brief What to tell the owner, in three parts.
 *
 * Split rather than one string because the three have different jobs and the UI
 * places them differently: the headline goes next to a status dot, the detail
 * explains it, and the next step is the only part that is ever an instruction.
 */
struct RemoteDiagnosis
{
    RemoteStage stage = RemoteStage::NotConfigured;

    /**
     * @brief Whether this stops the library being reachable from another device.
     *
     * False for the certificate stages below CertificateWrongName: plain HTTP over
     * the overlay is still reachable, and Tailscale encrypts it end to end anyway, so
     * calling that a failure would overstate it. True for the wrong name, because a
     * certificate a browser refuses is worse than none at all.
     */
    bool blocking = false;

    QString headline;
    QString detail;

    /** Empty when there is nothing for the owner to do. */
    QString nextStep;

    /**
     * @brief The node's own health complaints, passed straight through.
     *
     * Carried alongside the stage rather than folded into it, and that is a
     * deliberate choice with a trade-off either way. As its own stage a node with one
     * permanent, harmless warning could never reach Ready; ignored altogether, the
     * single most useful message Tailscale produces goes unread:
     *
     *     "Tailscale failed to set the DNS configuration of your device:
     *      Access is denied."
     *
     * That one is the whole explanation for a link that works on the server's own
     * machine and resolves nowhere else, and nothing in NestDrive could deduce it.
     * So the stage stays a judgement about NestDrive's own setup, and these are
     * displayed beside it whatever the stage says.
     */
    QStringList warnings;
};

/**
 * @brief Works out the stage from @p facts. Pure.
 *
 * Deliberately says nothing about whether a *peer* can reach this server. Nothing
 * available on this machine can establish that: the node being online, the server
 * listening and the certificate being valid are all true of a machine whose firewall
 * is dropping every inbound connection. The nearest honest statement is
 * NoPeersOnline, which reports the tailnet's own view of how many other devices are
 * up, and the UI pairs it with the one test that does settle the question — opening
 * the link on the other device.
 */
RemoteDiagnosis diagnoseRemoteAccess(const RemoteFacts& facts);

/**
 * @brief What the viewing device needs, as the UI should state it.
 *
 * Kept here beside the diagnosis so the two cannot drift. Three things are commonly
 * believed and all three are wrong: that an exit node is needed, that a port has to
 * be forwarded, and that the link is one any browser can open. None is true of this
 * path, and each sends somebody off to change something that will not help.
 */
QString tailscaleViewingRequirements();

} // namespace core
