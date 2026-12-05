#include "core/Tls/TlsSelection.h"

#include <QObject>

namespace core {

TlsChoice chooseTls(RemoteMethod   effective,
                    bool           ownerWantsHttps,
                    const QString& ownerCertificatePath,
                    const QString& ownerPrivateKeyPath,
                    bool           ownerFilesExist,
                    const QString& tailscaleCertificatePath,
                    const QString& tailscalePrivateKeyPath,
                    bool           tailscaleFilesExist)
{
    TlsChoice choice;

    const auto useOwnerCertificate = [&](bool strict, const QString& reason) {
        choice.certificatePath = ownerCertificatePath;
        choice.privateKeyPath  = ownerPrivateKeyPath;
        choice.useHttps        = true;
        choice.mustSucceed     = strict;
        choice.reason          = reason;
    };

    const auto useManagedCertificate = [&](const QString& reason) {
        choice.certificatePath = tailscaleCertificatePath;
        choice.privateKeyPath  = tailscalePrivateKeyPath;
        choice.useHttps        = true;
        choice.mustSucceed     = false;
        choice.reason          = reason;
    };

    if (effective == RemoteMethod::Tailscale) {
        if (tailscaleFilesExist) {
            useManagedCertificate(
                QObject::tr("Using the certificate Tailscale issued for this "
                            "machine's own name."));
            return choice;
        }

        // No managed certificate yet. The owner's pair is not a substitute: it is
        // issued for their public hostname, so presenting it on a .ts.net address
        // gives a name mismatch — the one certificate error browsers will not let
        // anyone past quietly. Plain HTTP over the overlay is both reachable and
        // encrypted, and the renewer switches to HTTPS as soon as the certificate
        // arrives, without a restart.
        choice.useHttps = false;
        choice.reason =
            ownerWantsHttps
                ? QObject::tr("Starting on plain HTTP: the Tailscale certificate has "
                              "not arrived yet, and your own certificate is for a "
                              "different name so it would be refused here. HTTPS "
                              "starts by itself once the certificate is issued.")
                : QObject::tr("Starting on plain HTTP until Tailscale issues a "
                              "certificate, which happens without a restart.");
        return choice;
    }

    // Every other method: the owner's certificate, honoured strictly when asked for.
    if (ownerWantsHttps) {
        useOwnerCertificate(
            /*strict=*/true,
            ownerFilesExist
                ? QObject::tr("Using your own certificate, as HTTPS is switched on.")
                : QObject::tr("HTTPS is switched on but the certificate at %1 is not "
                              "there.")
                      .arg(ownerCertificatePath));
        return choice;
    }

    // On the public method the managed Tailscale certificate is useless and worse
    // than nothing, which is the mirror image of the rule at the top of this
    // function. The published address there is the DDNS hostname, and a `.ts.net`
    // certificate cannot cover it — so presenting it produces a name mismatch on
    // every visit, the one certificate error browsers will not let anyone past
    // quietly, and it trains whoever is being sent the link to click through
    // exactly the warning that distinguishes a real interception from an expected
    // one.
    //
    // Serving plain HTTP instead is not comfortable either: on this path the traffic
    // crosses the open internet, so the login password is exposed in a way it never
    // is over the overlay. Neither option is good, and the window says so —
    // MainWindow::checkPublicCertificate() warns whenever this path has no
    // certificate covering the hostname.
    if (effective == RemoteMethod::Public) {
        choice.useHttps = false;
        choice.reason =
            tailscaleFilesExist
                ? QObject::tr("Serving plain HTTP: the only certificate on disk is "
                              "Tailscale's, which cannot cover a public hostname. "
                              "Obtain one for your hostname — anything sent over "
                              "this link, including the password, is readable until "
                              "you do.")
                : QObject::tr("Serving plain HTTP: no certificate covers the public "
                              "hostname. Anything sent over this link, including the "
                              "password, is readable until one does.");
        return choice;
    }

    // Anywhere else, a managed certificate from an earlier Tailscale session is still
    // a real, browser-trusted certificate for this machine, and using it beats
    // plaintext at no cost — so a setup switched to local-network-only keeps its
    // padlock for anyone reaching it by that name.
    if (tailscaleFilesExist) {
        useManagedCertificate(
            QObject::tr("Using the certificate Tailscale issued, since one is "
                        "already on disk."));
        return choice;
    }

    choice.useHttps = false;
    choice.reason   = QObject::tr("Serving plain HTTP: no certificate is available.");
    return choice;
}

} // namespace core
