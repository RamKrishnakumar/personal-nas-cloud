#include "core/Tls/TlsSelection.h"

#include <QtTest>

using core::RemoteMethod;
using core::TlsChoice;

/**
 * @file
 * @brief Coverage for core::chooseTls().
 *
 * This decision was inline in MainWindow::onToggleServer() until v0.7, where no test
 * could reach it, and it was wrong in a way that made automatic HTTPS impossible on
 * the path it was written for. The sequence was:
 *
 *   1. useHttps was read first, and when true pinned the server to Server/certPath.
 *   2. That key's default is "cert.pem", which a packaged install does not ship —
 *      deliberately, because one shared private key is worse than none.
 *   3. So on a fresh install the setting named "use HTTPS" made the server refuse to
 *      start, reporting a missing file the owner had never been told to create.
 *   4. The only way out was to point certPath at NestDrive's own managed Tailscale
 *      file by hand, in a config.ini that on Windows lived somewhere unwritable.
 *
 * Every row below is one of the combinations that produced that, so the fix cannot be
 * undone by somebody reordering the branches for tidiness.
 */
class TestTlsSelection : public QObject
{
    Q_OBJECT

private slots:
    void tailscaleUsesTheManagedPairEvenWhenHttpsIsOn();
    void tailscaleNeverUsesTheOwnersCertificate();
    void tailscaleFallsBackToPlainHttpRatherThanRefusing();
    void tailscaleIsNeverStrictAboutItsOwnCertificate();

    void publicUsesTheOwnersCertificateStrictly();
    void publicIsStrictEvenWhenTheFileIsMissing();

    void publicNeverUsesTheTailscaleCertificate();
    void lanUsesAManagedCertificateItAlreadyHas();
    void lanServesPlainHttpWithNothingAvailable();

    void alwaysExplainsItself();

private:
    static constexpr const char* OwnerCert   = "cert.pem";
    static constexpr const char* OwnerKey    = "key.pem";
    static constexpr const char* ManagedCert = "tailscale-cert.pem";
    static constexpr const char* ManagedKey  = "tailscale-key.pem";

    static TlsChoice choose(RemoteMethod method,
                            bool         ownerWantsHttps,
                            bool         ownerFilesExist,
                            bool         managedFilesExist)
    {
        return core::chooseTls(method, ownerWantsHttps,
                               QLatin1String(OwnerCert), QLatin1String(OwnerKey),
                               ownerFilesExist,
                               QLatin1String(ManagedCert), QLatin1String(ManagedKey),
                               managedFilesExist);
    }
};

void TestTlsSelection::tailscaleUsesTheManagedPairEvenWhenHttpsIsOn()
{
    // The exact configuration that was broken, taken from a real config.ini:
    // useHttps=true on the Tailscale method. The managed certificate has to win.
    for (const bool ownerWantsHttps : { true, false }) {
        const TlsChoice choice = choose(RemoteMethod::Tailscale, ownerWantsHttps,
                                        /*ownerFilesExist=*/true,
                                        /*managedFilesExist=*/true);

        QVERIFY(choice.useHttps);
        QCOMPARE(choice.certificatePath, QLatin1String(ManagedCert));
        QCOMPARE(choice.privateKeyPath,  QLatin1String(ManagedKey));
    }
}

void TestTlsSelection::tailscaleNeverUsesTheOwnersCertificate()
{
    // Not even when it exists and the managed one does not. The owner's certificate
    // is issued for their public hostname, which cannot cover a .ts.net name, so
    // presenting it over MagicDNS produces the one browser error nobody is allowed
    // past quietly — strictly worse than the plain HTTP this falls back to, which
    // Tailscale encrypts anyway.
    const TlsChoice choice = choose(RemoteMethod::Tailscale,
                                    /*ownerWantsHttps=*/true,
                                    /*ownerFilesExist=*/true,
                                    /*managedFilesExist=*/false);

    QVERIFY(!choice.useHttps);
    QVERIFY(choice.certificatePath.isEmpty());
}

void TestTlsSelection::tailscaleFallsBackToPlainHttpRatherThanRefusing()
{
    const TlsChoice choice = choose(RemoteMethod::Tailscale,
                                    /*ownerWantsHttps=*/false,
                                    /*ownerFilesExist=*/false,
                                    /*managedFilesExist=*/false);

    QVERIFY(!choice.useHttps);
    QVERIFY(!choice.mustSucceed);
}

void TestTlsSelection::tailscaleIsNeverStrictAboutItsOwnCertificate()
{
    // A half-written file from a renewal that died mid-write is realistic, and
    // refusing to serve the library because of it would take away LAN access as well
    // for a problem the next renewal check fixes by itself.
    const TlsChoice choice = choose(RemoteMethod::Tailscale, false, false, true);

    QVERIFY(choice.useHttps);
    QVERIFY(!choice.mustSucceed);
}

void TestTlsSelection::publicUsesTheOwnersCertificateStrictly()
{
    const TlsChoice choice = choose(RemoteMethod::Public,
                                    /*ownerWantsHttps=*/true,
                                    /*ownerFilesExist=*/true,
                                    /*managedFilesExist=*/true);

    QVERIFY(choice.useHttps);
    QCOMPARE(choice.certificatePath, QLatin1String(OwnerCert));

    // Strict, and this is the one place strictness is right: they asked for
    // encryption on a link anybody on the internet can open, so a silent fall back
    // to plaintext would have them hand that link out believing otherwise.
    QVERIFY(choice.mustSucceed);
}

void TestTlsSelection::publicIsStrictEvenWhenTheFileIsMissing()
{
    const TlsChoice choice = choose(RemoteMethod::Public, true, false, false);

    QVERIFY(choice.useHttps);
    QVERIFY(choice.mustSucceed);

    // And says which file, because the owner is the only one who can put it there.
    QVERIFY(choice.reason.contains(QLatin1String(OwnerCert)));
}

void TestTlsSelection::publicNeverUsesTheTailscaleCertificate()
{
    // The mirror image of tailscaleNeverUsesTheOwnersCertificate(), and the case that
    // only showed up once a public link was actually attempted: the published address
    // is the DDNS hostname, and a .ts.net certificate cannot cover it. Serving it
    // would put a name-mismatch interstitial in front of every visitor — and teach
    // whoever was sent the link to click through the one warning that distinguishes
    // a real interception from an expected one.
    const TlsChoice choice = choose(RemoteMethod::Public,
                                    /*ownerWantsHttps=*/false,
                                    /*ownerFilesExist=*/false,
                                    /*managedFilesExist=*/true);

    QVERIFY(!choice.useHttps);
    QVERIFY(choice.certificatePath.isEmpty());

    // And it says why, because plain HTTP on the open internet exposes the login
    // password and the owner has to know that is the trade being made.
    QVERIFY(choice.reason.contains(QLatin1String("password")));
}

void TestTlsSelection::lanUsesAManagedCertificateItAlreadyHas()
{
    // A setup switched to local-network-only keeps its padlock: the certificate is
    // real and browser-trusted whatever the method, and using it costs nothing.
    const TlsChoice choice = choose(RemoteMethod::LanOnly,
                                    /*ownerWantsHttps=*/false,
                                    /*ownerFilesExist=*/false,
                                    /*managedFilesExist=*/true);

    QVERIFY(choice.useHttps);
    QCOMPARE(choice.certificatePath, QLatin1String(ManagedCert));
    QVERIFY(!choice.mustSucceed);
}

void TestTlsSelection::lanServesPlainHttpWithNothingAvailable()
{
    const TlsChoice choice = choose(RemoteMethod::LanOnly, false, false, false);

    QVERIFY(!choice.useHttps);
    QVERIFY(!choice.mustSucceed);
}

void TestTlsSelection::alwaysExplainsItself()
{
    // The reason reaches the log on every start, and it is the only record of why a
    // server came up on http when the owner expected https. An empty one would make
    // that unanswerable.
    for (const auto method : { RemoteMethod::Auto, RemoteMethod::Tailscale,
                               RemoteMethod::Public, RemoteMethod::LanOnly }) {
        for (const bool wantsHttps : { true, false }) {
            for (const bool ownerFiles : { true, false }) {
                for (const bool managedFiles : { true, false }) {
                    const TlsChoice choice =
                        choose(method, wantsHttps, ownerFiles, managedFiles);

                    QVERIFY2(!choice.reason.isEmpty(),
                             "chooseTls() returned a choice with no reason");

                    // And a choice that serves HTTPS always names both files, or
                    // FileServer would be asked to load an empty path.
                    if (choice.useHttps) {
                        QVERIFY(!choice.certificatePath.isEmpty());
                        QVERIFY(!choice.privateKeyPath.isEmpty());
                    }
                }
            }
        }
    }
}

QTEST_MAIN(TestTlsSelection)
#include "tst_tlsselection.moc"
