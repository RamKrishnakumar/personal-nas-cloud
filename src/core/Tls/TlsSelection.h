#pragma once

#include <QString>

#include "core/Remote/RemoteMethod.h"

namespace core {

/** Which certificate the server should start with, and how hard to insist. */
struct TlsChoice
{
    /** Empty when the server should serve plain HTTP. */
    QString certificatePath;
    QString privateKeyPath;

    bool useHttps = false;

    /**
     * @brief Whether a certificate that will not load should stop the server.
     *
     * True only where the owner asked for HTTPS with their own certificate. There a
     * silent fall back to plain HTTP is the worst outcome available: they asked for
     * encryption, would not be told they had not got it, and would hand out a link
     * believing otherwise.
     *
     * False on the Tailscale path, where the certificate is NestDrive's own and a
     * half-written file from an interrupted renewal is a realistic cause. Serving the
     * library over the overlay — which Tailscale encrypts anyway — beats refusing to
     * serve it, and the next renewal check replaces the file.
     */
    bool mustSucceed = false;

    /** Why, for the log and the window. Never empty. */
    QString reason;
};

/**
 * @brief Picks the certificate to start with.
 *
 * ### The bug this function exists to fix
 *
 * Until v0.7 the start path read `Server/useHttps` first and, when it was true, used
 * `Server/certPath` and `Server/keyPath` and nothing else. On the Tailscale path that
 * is the wrong pair twice over:
 *
 *   - Their defaults are `cert.pem` and `key.pem`, which a fresh install does not
 *     have. So `useHttps=true` — the setting whose name says "serve HTTPS" — made the
 *     server refuse to start at all, with a TLS error naming a file the owner had
 *     never created.
 *   - When they do exist they are the owner's certificate for their own public
 *     hostname, which cannot cover a `.ts.net` name. Serving it over the MagicDNS
 *     address produces the browser interstitial that having a real certificate exists
 *     to remove.
 *
 * The only way out was to point `certPath` at the managed Tailscale file by hand,
 * which is exactly the manual editing the Settings dialog is meant to end. So on the
 * Tailscale path the managed pair now wins outright, whatever `useHttps` says.
 *
 * `useHttps` keeps its documented meaning on the other paths: the owner supplying a
 * certificate for a public hostname, where it is honoured strictly.
 *
 * Pure, so each row of the table above is one assertion rather than a machine with
 * Tailscale installed in a particular state.
 *
 * @param effective The method actually in use — core::resolveRemoteMethod()'s result,
 *        not what was configured. A Public link that fell back to Tailscale has to be
 *        treated as Tailscale here or the fallback serves the wrong certificate.
 * @param tailscaleFilesExist Whether both managed files are on disk, already resolved
 *        through core::resolveTlsPath().
 * @param ownerFilesExist Likewise for the owner's pair.
 */
TlsChoice chooseTls(RemoteMethod   effective,
                    bool           ownerWantsHttps,
                    const QString& ownerCertificatePath,
                    const QString& ownerPrivateKeyPath,
                    bool           ownerFilesExist,
                    const QString& tailscaleCertificatePath,
                    const QString& tailscalePrivateKeyPath,
                    bool           tailscaleFilesExist);

} // namespace core
