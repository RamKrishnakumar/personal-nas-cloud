#pragma once

#include <QDialog>
#include <QHash>
#include <QString>

#include "core/Remote/RemoteDiagnostics.h"
#include "core/Settings/SettingsDraft.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

/**
 * @class SettingsDialog
 * @brief Every setting NestDrive has, in one place, with no file to edit.
 *
 * ### Why this exists
 *
 * Until v0.7 the only way to turn HTTPS on, name a DDNS host, or tell NestDrive where
 * Tailscale was installed was to find config.ini and edit it by hand. On a packaged
 * install that was close to impossible: the file lived beside the executable, which
 * on Windows is under Program Files and not writable, and on macOS is inside the
 * application bundle. The practical effect was that the defaults were the only
 * settings most installs would ever have — so a default that was wrong for somebody
 * was permanent for them.
 *
 * ### Save semantics
 *
 * Nothing is applied while the dialog is open. Edits go into a core::SettingsDraft,
 * the whole draft is validated when Save is pressed, and a draft with any problem in
 * it is not written at all — the problems appear beside the fields that caused them
 * instead. A half-applied configuration is the one outcome worth working to avoid: it
 * cannot be recovered from by pressing Cancel.
 *
 * ### Live information
 *
 * The dialog shows what Tailscale and the server are actually doing, but it does not
 * ask them. It emits recheckRequested() and probeRequested() and waits to be told,
 * which keeps every subprocess and socket in the window that already owns them, and
 * keeps this class free of anything a test would have to stand up.
 */
class SettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SettingsDialog(const core::SettingsDraft& current,
                            QWidget*                   parent = nullptr);

    /** The edited settings. Meaningful once exec() has returned Accepted. */
    core::SettingsDraft draft() const { return m_draft; }

    /** Pushes in the current remote-access diagnosis and the URL it applies to. */
    void setRemoteStatus(const core::RemoteDiagnosis& diagnosis, const QString& url);

    /**
     * @brief The method actually in use, and why it differs from the chosen one.
     *
     * These are not always the same thing, and the gap is confusing without being
     * stated. A connection behind the provider's NAT cannot carry a public link, so
     * core::resolveRemoteMethod() falls back to Tailscale — leaving the selector
     * reading "Public link" while the status panel describes a tailnet and the
     * address below it is a `.ts.net` name. Shown here because the combo box above
     * cannot show it: it has to go on displaying what was chosen, or saving the
     * dialog would silently rewrite the owner's preference to whatever happened to
     * work today.
     *
     * @param note Empty when the two agree.
     */
    void setMethodInUse(const QString& description, const QString& note);

    /** Pushes in what was found for the tailscale binary. Either may be empty. */
    void setTailscaleInfo(const QString& executable, const QString& versionLine);

    /** Pushes in the result of a core::ListenerProbe run. */
    void setProbeResult(bool reached, const QString& detail);

    /** Shown so the owner can find the file for a backup, and never its contents. */
    void setConfigFilePath(const QString& path);

    /**
     * @brief Where the managed certificate pair actually resolves to.
     *
     * Shown in Advanced beside the filenames, because the filenames are relative and
     * "tailscale-cert.pem" on its own tells nobody which directory it is in — which
     * was the first question asked when the file turned out to be unwritable.
     */
    void setManagedCertificateLocations(const QString& certificate,
                                        const QString& privateKey);

    /**
     * @brief Pushes in the result of the test message.
     *
     * Needed because a mail server's refusal is the only thing that explains most
     * failures — "app password not accepted" against "no such host" against "the
     * From address is not yours" — and none of them can be guessed from here.
     */
    void setEmailTestResult(bool ok, const QString& detail);

signals:
    /** The owner pressed Re-check: query Tailscale and the certificate again. */
    void recheckRequested();

    /** The owner pressed Test the connection: run a core::ListenerProbe. */
    void probeRequested();

    /**
     * @brief The owner pressed Send a test email.
     *
     * Carries the account as it stands in the dialog, not as it stands in config.ini.
     * Testing the saved settings instead would make it impossible to try a correction
     * without committing it first, which is the wrong way round for the one control
     * whose entire purpose is finding out whether what you just typed works.
     */
    void testEmailRequested(const core::SettingsDraft& draft);

private slots:
    /** Validates everything, and accepts only if there is nothing to report. */
    void onSave();

    /**
     * @brief Shows the tail of the log in a modal window.
     *
     * Reads the last 200 lines rather than the file, so it opens instantly however
     * large the size cap is later made. The window offers a copy button because the
     * reason somebody opens this is usually to send what is in it to somebody else.
     */
    void onViewLog();

private:
    QWidget* buildStoragePage();
    QWidget* buildRemotePage();
    QWidget* buildTailscalePage();
    QWidget* buildPublicPage();
    QWidget* buildNotificationsPage();
    QWidget* buildAdvancedPage();

    /** Copies the controls into m_draft. Does no validation. */
    void collect();

    /** Clears every inline error, then shows the ones in @p problems. */
    void showProblems(const QList<core::SettingsProblem>& problems);

    /**
     * @brief Registers an inline error label for @p field under @p row.
     *
     * One label per field rather than a single summary at the top: an error that is
     * not beside the control it is about has to be read, matched to a field by name,
     * and then found — and the field names in a summary never quite match the labels.
     */
    QLabel* addErrorLabel(class QFormLayout* form, core::SettingsField field);

    /** Greys out the fields a method does not use, rather than hiding them. */
    void refreshEnabledState();

    core::SettingsDraft m_draft;

    // ── Storage ──────────────────────────────────────────────────────────────
    QLineEdit* m_nasRoot = nullptr;
    QSpinBox*  m_port    = nullptr;

    // ── Remote access ────────────────────────────────────────────────────────
    QComboBox* m_method          = nullptr;
    QLabel*    m_methodInUse     = nullptr;
    QLabel*    m_statusHeadline  = nullptr;
    QLabel*    m_statusDetail    = nullptr;
    QLabel*    m_statusWarnings  = nullptr;
    QLabel*    m_statusNextStep  = nullptr;
    QLineEdit* m_remoteUrl       = nullptr;
    QLabel*    m_probeResult     = nullptr;
    QPushButton* m_probeButton   = nullptr;

    // ── Tailscale ────────────────────────────────────────────────────────────
    QCheckBox* m_autoDetect     = nullptr;
    QLineEdit* m_tailscalePath  = nullptr;
    QPushButton* m_browseTailscale = nullptr;
    QLabel*    m_tailscaleFound = nullptr;
    QCheckBox* m_useTailscaleCert = nullptr;

    // ── Public link ──────────────────────────────────────────────────────────
    QComboBox* m_connectionType = nullptr;
    QLineEdit* m_ddnsHostname = nullptr;
    QLineEdit* m_ddnsUpdateHostname = nullptr;
    QLineEdit* m_ddnsUsername = nullptr;
    QLineEdit* m_ddnsPassword = nullptr;
    QCheckBox* m_useHttps     = nullptr;
    QLineEdit* m_certPath     = nullptr;
    QLineEdit* m_keyPath      = nullptr;
    QCheckBox* m_upnp         = nullptr;

    // ── Notifications ────────────────────────────────────────────────────────
    QCheckBox*   m_emailEnabled   = nullptr;
    QLineEdit*   m_emailRecipient = nullptr;
    QLineEdit*   m_smtpHost       = nullptr;
    QSpinBox*    m_smtpPort       = nullptr;
    QComboBox*   m_smtpSecurity   = nullptr;
    QLineEdit*   m_smtpUsername   = nullptr;
    QLineEdit*   m_smtpPassword   = nullptr;
    QLineEdit*   m_emailSender    = nullptr;
    QPushButton* m_sendTestEmail  = nullptr;
    QLabel*      m_emailTestResult = nullptr;

    // ── Advanced ─────────────────────────────────────────────────────────────
    QLineEdit* m_tailscaleCertPath = nullptr;
    QLineEdit* m_tailscaleKeyPath  = nullptr;
    QSpinBox*  m_certRenewDays     = nullptr;
    QLabel*    m_managedLocations  = nullptr;
    QLabel*    m_configFilePath    = nullptr;

    // ── Diagnostics ──────────────────────────────────────────────────────────
    QCheckBox* m_verboseDiagnostics = nullptr;
    QLabel*    m_logFilePath        = nullptr;

    QHash<int, QLabel*> m_errors;   ///< core::SettingsField → its inline error label
};
