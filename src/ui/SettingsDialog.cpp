#include "ui/SettingsDialog.h"

#include "core/Diagnostics/Logger.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace {

/// Shared by every inline error label. Red, small, and wrapped.
constexpr const char* ErrorStyle = "color: #d04040; font-size: 11px;";

/// Explanatory text that is not an error. Quieter than the body text.
constexpr const char* HintStyle = "color: #808894; font-size: 11px;";

/**
 * @brief A read-only field for a path or a URL, with a button beside it.
 *
 * A QLineEdit rather than a QLabel for anything long, and this is the whole reason
 * the window stopped growing wider than the screen: QLabel::sizeHint() is as wide as
 * its text, so a MagicDNS name in a label pushes the layout out to fit, and a layout
 * has no way to push back. QLineEdit's size hint is a fixed number of characters
 * whatever it contains, and it scrolls. It is also selectable, which a label is not
 * by default — so the text can be copied even if the Copy button is missed.
 */
QLineEdit* makeReadOnlyField(const QString& placeholder, QWidget* parent)
{
    auto* field = new QLineEdit(parent);
    field->setReadOnly(true);
    field->setPlaceholderText(placeholder);
    field->setMinimumWidth(240);
    field->setCursorPosition(0);
    return field;
}

/** A row of [line edit] [Browse…], returned as a widget for a form layout. */
QWidget* withBrowseButton(QLineEdit* field, QPushButton* button, QWidget* parent)
{
    auto* row    = new QWidget(parent);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    layout->addWidget(field, 1);
    layout->addWidget(button);
    return row;
}

/** Wraps @p page so a small or heavily scaled screen can still reach every field. */
QWidget* scrollable(QWidget* page)
{
    auto* area = new QScrollArea;
    area->setWidget(page);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    return area;
}

} // namespace

SettingsDialog::SettingsDialog(const core::SettingsDraft& current, QWidget* parent)
    : QDialog(parent)
    , m_draft(current)
{
    setWindowTitle(tr("NestDrive settings"));

    auto* layout = new QVBoxLayout(this);

    auto* tabs = new QTabWidget(this);
    tabs->addTab(scrollable(buildStoragePage()),   tr("&Storage"));
    tabs->addTab(scrollable(buildRemotePage()),    tr("&Remote access"));
    tabs->addTab(scrollable(buildTailscalePage()), tr("&Tailscale"));
    tabs->addTab(scrollable(buildPublicPage()),    tr("&Public link"));
    tabs->addTab(scrollable(buildNotificationsPage()), tr("&Notifications"));
    tabs->addTab(scrollable(buildAdvancedPage()),  tr("Ad&vanced"));
    layout->addWidget(tabs);

    // StandardButtons rather than two QPushButtons, so the order follows the
    // platform: Save on the right on Windows, on the left on macOS. Getting that
    // wrong is the sort of thing that makes an application feel foreign.
    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);

    buttons->button(QDialogButtonBox::Save)->setDefault(true);

    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::onSave);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    refreshEnabledState();

    resize(620, 520);
}

// ── Inline errors ────────────────────────────────────────────────────────────

QLabel* SettingsDialog::addErrorLabel(QFormLayout* form, core::SettingsField field)
{
    auto* label = new QLabel(this);
    label->setStyleSheet(QLatin1String(ErrorStyle));
    label->setWordWrap(true);
    label->setVisible(false);

    // Spanning the whole row rather than sitting in the label column, where a
    // sentence would either be elided or widen the column the controls line up
    // against.
    form->addRow(label);

    m_errors.insert(int(field), label);
    return label;
}

void SettingsDialog::showProblems(const QList<core::SettingsProblem>& problems)
{
    for (QLabel* label : m_errors) {
        label->clear();
        label->setVisible(false);
    }

    for (const core::SettingsProblem& problem : problems) {
        QLabel* label = m_errors.value(int(problem.field));
        if (!label)
            continue;

        // Appended rather than replaced: one field can collect two problems — a DDNS
        // hostname can be both required and malformed — and the second would
        // otherwise silently replace the first.
        const QString existing = label->text();
        label->setText(existing.isEmpty()
                           ? problem.message
                           : existing + QLatin1Char('\n') + problem.message);
        label->setVisible(true);
    }
}

// ── Storage ──────────────────────────────────────────────────────────────────

QWidget* SettingsDialog::buildStoragePage()
{
    auto* page = new QWidget(this);
    auto* form = new QFormLayout(page);

    m_nasRoot = new QLineEdit(m_draft.nasRoot, page);
    m_nasRoot->setPlaceholderText(tr("The folder shared with your devices"));

    auto* browse = new QPushButton(tr("&Browse…"), page);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString current = m_nasRoot->text();
        const QString chosen  = QFileDialog::getExistingDirectory(
            this, tr("Choose the folder to share"),
            QDir(current).exists() ? current : QDir::homePath(),
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

        if (!chosen.isEmpty())
            m_nasRoot->setText(chosen);
    });

    form->addRow(tr("Storage &folder"),
                 withBrowseButton(m_nasRoot, browse, page));
    addErrorLabel(form, core::SettingsField::NasRoot);

    m_port = new QSpinBox(page);
    m_port->setRange(1, 65535);
    m_port->setValue(m_draft.port);
    m_port->setGroupSeparatorShown(false);
    form->addRow(tr("&Port"), m_port);
    addErrorLabel(form, core::SettingsField::Port);

    auto* hint = new QLabel(
        tr("The port appears in every address NestDrive hands out. Changing it while "
           "the server is running needs the server restarted, which NestDrive will "
           "offer to do."),
        page);
    hint->setStyleSheet(QLatin1String(HintStyle));
    hint->setWordWrap(true);
    form->addRow(hint);

    return page;
}

// ── Remote access ────────────────────────────────────────────────────────────

QWidget* SettingsDialog::buildRemotePage()
{
    auto* page   = new QWidget(this);
    auto* layout = new QVBoxLayout(page);

    auto* form = new QFormLayout();

    m_method = new QComboBox(page);
    for (const auto method : { core::RemoteMethod::Auto,
                               core::RemoteMethod::Tailscale,
                               core::RemoteMethod::Public,
                               core::RemoteMethod::LanOnly }) {
        m_method->addItem(core::describeRemoteMethod(method), int(method));
    }

    if (const int index = m_method->findData(int(m_draft.method)); index >= 0)
        m_method->setCurrentIndex(index);

    connect(m_method, &QComboBox::currentIndexChanged,
            this, [this] { refreshEnabledState(); });

    form->addRow(tr("&How it is reached"), m_method);

    // Filled in by setMethodInUse(). Hidden rather than blank when the chosen method
    // is the one in use, so the row does not draw attention to agreement.
    m_methodInUse = new QLabel(page);
    m_methodInUse->setWordWrap(true);
    m_methodInUse->setStyleSheet(QLatin1String(HintStyle));
    m_methodInUse->setVisible(false);
    form->addRow(QString(), m_methodInUse);

    layout->addLayout(form);

    // ── What Tailscale and the server are actually doing ──────────────────────
    auto* status       = new QGroupBox(tr("Status"), page);
    auto* statusLayout = new QVBoxLayout(status);

    m_statusHeadline = new QLabel(tr("Not checked yet."), status);
    m_statusHeadline->setWordWrap(true);
    m_statusHeadline->setStyleSheet(QStringLiteral("font-weight: bold;"));

    m_statusDetail = new QLabel(status);
    m_statusDetail->setWordWrap(true);

    m_statusNextStep = new QLabel(status);
    m_statusNextStep->setWordWrap(true);
    m_statusNextStep->setStyleSheet(
        QStringLiteral("background: #1f2b3a; color: #cfe0f5; padding: 6px; "
                       "border-radius: 4px;"));
    m_statusNextStep->setVisible(false);

    // Tailscale's own complaints, shown whatever the stage says — see
    // core::RemoteDiagnosis::warnings. The one that matters is "failed to set the DNS
    // configuration of your device", which is the whole explanation for a link that
    // works here and resolves on no other device, and which NestDrive could not have
    // worked out for itself.
    m_statusWarnings = new QLabel(status);
    m_statusWarnings->setWordWrap(true);
    m_statusWarnings->setTextFormat(Qt::PlainText);   // Another program's words.
    m_statusWarnings->setStyleSheet(
        QStringLiteral("background: #3a2a1a; color: #f0d0a0; padding: 6px; "
                       "border-radius: 4px;"));
    m_statusWarnings->setVisible(false);

    statusLayout->addWidget(m_statusHeadline);
    statusLayout->addWidget(m_statusDetail);
    statusLayout->addWidget(m_statusWarnings);
    statusLayout->addWidget(m_statusNextStep);

    m_remoteUrl = makeReadOnlyField(tr("No address yet"), status);

    auto* copy = new QPushButton(tr("&Copy"), status);
    connect(copy, &QPushButton::clicked, this, [this] {
        m_remoteUrl->selectAll();
        m_remoteUrl->copy();
        m_remoteUrl->setCursorPosition(0);
    });

    auto* urlForm = new QFormLayout();
    urlForm->addRow(tr("Address"), withBrowseButton(m_remoteUrl, copy, status));
    statusLayout->addLayout(urlForm);

    auto* buttons = new QHBoxLayout();

    auto* recheck = new QPushButton(tr("Re-chec&k"), status);
    connect(recheck, &QPushButton::clicked,
            this, &SettingsDialog::recheckRequested);

    m_probeButton = new QPushButton(tr("&Test the connection"), status);
    m_probeButton->setToolTip(
        tr("Opens one connection to the address above and closes it again."));
    connect(m_probeButton, &QPushButton::clicked, this, [this] {
        m_probeResult->setText(tr("Testing…"));
        m_probeResult->setVisible(true);
        emit probeRequested();
    });

    buttons->addWidget(recheck);
    buttons->addWidget(m_probeButton);
    buttons->addStretch();
    statusLayout->addLayout(buttons);

    m_probeResult = new QLabel(status);
    m_probeResult->setWordWrap(true);
    m_probeResult->setStyleSheet(QLatin1String(HintStyle));
    m_probeResult->setVisible(false);
    statusLayout->addWidget(m_probeResult);

    layout->addWidget(status);

    // ── What the other device needs ──────────────────────────────────────────
    // Stated in the dialog rather than left to the documentation, because the three
    // things people wrongly believe about this path all cost them an afternoon: that
    // an exit node is involved, that a port has to be forwarded, and that the link is
    // one anybody can open.
    auto* requirements = new QGroupBox(tr("On the device you are viewing from"), page);
    auto* requirementsLayout = new QVBoxLayout(requirements);

    auto* explanation = new QLabel(core::tailscaleViewingRequirements(), requirements);
    explanation->setWordWrap(true);
    requirementsLayout->addWidget(explanation);
    layout->addWidget(requirements);

    layout->addStretch();
    return page;
}

// ── Tailscale ────────────────────────────────────────────────────────────────

QWidget* SettingsDialog::buildTailscalePage()
{
    auto* page = new QWidget(this);
    auto* form = new QFormLayout(page);

    m_autoDetect = new QCheckBox(tr("&Detect automatically"), page);
    m_autoDetect->setChecked(m_draft.autoDetectTailscale);
    m_autoDetect->setToolTip(
        tr("Looks beside NestDrive, then on PATH. Right for every normal install."));
    form->addRow(QString(), m_autoDetect);

    // The usual install location for this platform, as a placeholder rather than a
    // value: it is a hint about the shape of the answer, and writing it in would turn
    // auto-detection off for everybody who opened the dialog.
#ifdef Q_OS_WIN
    const QString example = QStringLiteral("C:/Program Files/Tailscale/tailscale.exe");
#elif defined(Q_OS_MACOS)
    const QString example = QStringLiteral("/usr/local/bin/tailscale");
#else
    const QString example = QStringLiteral("/usr/bin/tailscale");
#endif

    m_tailscalePath = new QLineEdit(m_draft.tailscalePath, page);
    m_tailscalePath->setPlaceholderText(example);

    m_browseTailscale = new QPushButton(tr("B&rowse…"), page);
    connect(m_browseTailscale, &QPushButton::clicked, this, [this] {
        const QString chosen = QFileDialog::getOpenFileName(
            this, tr("Find the tailscale program"),
            m_tailscalePath->text().isEmpty() ? QDir::rootPath()
                                              : m_tailscalePath->text());

        if (!chosen.isEmpty())
            m_tailscalePath->setText(chosen);
    });

    connect(m_autoDetect, &QCheckBox::toggled,
            this, [this] { refreshEnabledState(); });

    form->addRow(tr("Program &path"),
                 withBrowseButton(m_tailscalePath, m_browseTailscale, page));
    addErrorLabel(form, core::SettingsField::TailscalePath);

    m_tailscaleFound = new QLabel(tr("Not checked yet."), page);
    m_tailscaleFound->setWordWrap(true);
    m_tailscaleFound->setStyleSheet(QLatin1String(HintStyle));
    form->addRow(tr("Found"), m_tailscaleFound);

    m_useTailscaleCert = new QCheckBox(
        tr("Obtain and renew a browser-trusted certificate automatically"), page);
    m_useTailscaleCert->setChecked(m_draft.useTailscaleCert);
    m_useTailscaleCert->setToolTip(
        tr("Requests a certificate for this machine's own Tailscale name, which is "
           "the only way to serve HTTPS without a warning. NestDrive keeps it in its "
           "own files and never touches yours."));
    form->addRow(QString(), m_useTailscaleCert);

    auto* note = new QLabel(
        tr("You do not need to set any certificate filenames for this. NestDrive "
           "keeps the pair it manages separately from your own, and the names can be "
           "changed under Advanced if Tailscale ever writes somewhere else."),
        page);
    note->setStyleSheet(QLatin1String(HintStyle));
    note->setWordWrap(true);
    form->addRow(note);

    return page;
}

// ── Public link ──────────────────────────────────────────────────────────────

QWidget* SettingsDialog::buildPublicPage()
{
    auto* page = new QWidget(this);
    auto* form = new QFormLayout(page);

    auto* scope = new QLabel(
        tr("These settings are only used by the <b>Public link</b> method, which "
           "needs a connection whose router holds the address the internet sees. "
           "They are ignored on the Tailscale and local-network methods."),
        page);
    scope->setWordWrap(true);
    scope->setStyleSheet(QLatin1String(HintStyle));
    form->addRow(scope);

    // ── The override that unblocks the public link ────────────────────────────
    // Detection answers Unknown whenever the router will not report its address over
    // UPnP, and resolveRemoteMethod() then refuses the public link rather than hand
    // out a guess that times out. The owner can settle it and NestDrive cannot, so
    // the answer has to be enterable — and until now the only way to enter it was to
    // hand-edit a config.ini that an installed Windows build could not write.
    m_connectionType = new QComboBox(page);
    m_connectionType->addItem(tr("Detect automatically"),
                              int(core::ConnectionType::Unknown));
    m_connectionType->addItem(tr("My router holds the public address"),
                              int(core::ConnectionType::PublicIp));
    m_connectionType->addItem(tr("Behind a second router of mine"),
                              int(core::ConnectionType::DoubleNat));
    m_connectionType->addItem(tr("Behind my provider's NAT"),
                              int(core::ConnectionType::CarrierNat));

    if (const int index = m_connectionType->findData(int(m_draft.connectionType));
        index >= 0) {
        m_connectionType->setCurrentIndex(index);
    }

    form->addRow(tr("This &connection"), m_connectionType);

    auto* howToTell = new QLabel(
        tr("Leave this on <b>Detect automatically</b> unless NestDrive says the "
           "connection could not be confirmed. To settle it yourself, compare the WAN "
           "address on your router's admin page against what whatismyip.com reports. "
           "The same number means your router holds the public address; different "
           "numbers mean your provider operates a NAT in between, and no setting here "
           "or on the router can make a public link work."),
        page);
    howToTell->setWordWrap(true);
    howToTell->setStyleSheet(QLatin1String(HintStyle));
    form->addRow(howToTell);

    m_ddnsHostname = new QLineEdit(m_draft.ddnsHostname, page);
    m_ddnsHostname->setPlaceholderText(tr("nestdrive.ddns.net"));
    form->addRow(tr("&Hostname"), m_ddnsHostname);
    addErrorLabel(form, core::SettingsField::DdnsHostname);

    m_ddnsUsername = new QLineEdit(m_draft.ddnsUsername, page);
    form->addRow(tr("No-IP &username"), m_ddnsUsername);
    addErrorLabel(form, core::SettingsField::DdnsUsername);

    m_ddnsPassword = new QLineEdit(m_draft.ddnsPassword, page);

    // Password, not PasswordEchoOnEdit: the second shows the characters back while
    // they are being typed, which defeats the point in a shared room and is the one
    // place a stored password could reappear on screen.
    m_ddnsPassword->setEchoMode(QLineEdit::Password);
    form->addRow(tr("No-IP pass&word"), m_ddnsPassword);
    addErrorLabel(form, core::SettingsField::DdnsPassword);

    // Separate from the hostname above, because for a DDNS Key they are different
    // values and No-IP's own setup instructions give you the one that goes here.
    m_ddnsUpdateHostname = new QLineEdit(m_draft.ddnsUpdateHostname, page);
    m_ddnsUpdateHostname->setPlaceholderText(
        tr("Leave empty — same as the hostname above"));
    form->addRow(tr("Hostname to &update"), m_ddnsUpdateHostname);
    addErrorLabel(form, core::SettingsField::DdnsUpdateHostname);

    auto* keyNote = new QLabel(
        tr("Only needed for a No-IP <b>DDNS Key</b>. A key's username and password "
           "cover a group of hostnames, and No-IP expects the literal keyword "
           "<tt>all.ddnskey.com</tt> here — it means \"every hostname this key "
           "covers\". It is not an address anyone can open, so your own hostname "
           "stays in the field above as the one that is shared and certified."),
        page);
    keyNote->setWordWrap(true);
    keyNote->setStyleSheet(QLatin1String(HintStyle));
    form->addRow(keyNote);

    auto* provider = new QLabel(
        tr("NestDrive speaks No-IP's update protocol. Another provider's hostname "
           "will not be updated by these fields even if it resolves."),
        page);
    provider->setWordWrap(true);
    provider->setStyleSheet(QLatin1String(HintStyle));
    form->addRow(provider);

    m_useHttps = new QCheckBox(tr("Serve HTTPS using my own certificate"), page);
    m_useHttps->setChecked(m_draft.useHttps);
    connect(m_useHttps, &QCheckBox::toggled, this, [this] { refreshEnabledState(); });
    form->addRow(QString(), m_useHttps);

    const auto addCertificateRow = [this, form, page](const QString&      label,
                                                      QLineEdit*&         field,
                                                      const QString&      value,
                                                      const QString&      filter,
                                                      core::SettingsField which) {
        field = new QLineEdit(value, page);

        auto* browse = new QPushButton(tr("Brow&se…"), page);
        connect(browse, &QPushButton::clicked, this, [this, field, filter] {
            const QString chosen = QFileDialog::getOpenFileName(
                this, tr("Choose the file"),
                field->text().isEmpty() ? QDir::homePath() : field->text(), filter);

            if (!chosen.isEmpty())
                field->setText(chosen);
        });

        form->addRow(label, withBrowseButton(field, browse, page));
        addErrorLabel(form, which);
    };

    addCertificateRow(tr("&Certificate"), m_certPath, m_draft.certPath,
                      tr("Certificates (*.pem *.crt *.cer);;All files (*)"),
                      core::SettingsField::CertPath);

    addCertificateRow(tr("Private &key"), m_keyPath, m_draft.keyPath,
                      tr("Keys (*.pem *.key);;All files (*)"),
                      core::SettingsField::KeyPath);

    auto* certificateNote = new QLabel(
        tr("Yours to manage: NestDrive only reads these and warns when one is wrong "
           "or close to expiry. The tool that issued it — win-acme or certbot — keeps "
           "renewing it on its own schedule, which carries on working while NestDrive "
           "is closed."),
        page);
    certificateNote->setWordWrap(true);
    certificateNote->setStyleSheet(QLatin1String(HintStyle));
    form->addRow(certificateNote);

    m_upnp = new QCheckBox(tr("Allow NestDrive to ask the router to forward the port"),
                           page);
    m_upnp->setChecked(m_draft.upnpPortForward);
    form->addRow(QString(), m_upnp);

    return page;
}

// ── Advanced ─────────────────────────────────────────────────────────────────

QWidget* SettingsDialog::buildNotificationsPage()
{
    auto* page = new QWidget(this);
    auto* form = new QFormLayout(page);

    auto* scope = new QLabel(
        tr("NestDrive can email you the link to your library whenever it changes — "
           "when your provider hands out a new address, for instance, or when you "
           "switch between remote methods. Nothing is sent while sharing is limited "
           "to this network, because there would be no link that works anywhere "
           "else."),
        page);
    scope->setWordWrap(true);
    scope->setStyleSheet(QLatin1String(HintStyle));
    form->addRow(scope);

    m_emailEnabled = new QCheckBox(tr("&Email me the link when it changes"), page);
    m_emailEnabled->setChecked(m_draft.emailNotifications);
    form->addRow(m_emailEnabled);

    m_emailRecipient = new QLineEdit(m_draft.emailRecipient, page);
    m_emailRecipient->setPlaceholderText(tr("you@example.com"));
    form->addRow(tr("Send &to"), m_emailRecipient);
    addErrorLabel(form, core::SettingsField::EmailRecipient);

    // ── The mailbox it is sent through ────────────────────────────────────────
    auto* why = new QLabel(
        tr("Sent through your own mailbox. There is no free service NestDrive could "
           "send through on your behalf — a key built into a published application "
           "gets found and used by other people within days — so this asks for an "
           "account you already have. Nothing is shared with anyone who was not "
           "already handling your email."),
        page);
    why->setWordWrap(true);
    why->setStyleSheet(QLatin1String(HintStyle));
    form->addRow(why);

    m_smtpHost = new QLineEdit(m_draft.smtpHost, page);
    m_smtpHost->setPlaceholderText(tr("smtp.gmail.com"));
    form->addRow(tr("Mail &server"), m_smtpHost);
    addErrorLabel(form, core::SettingsField::SmtpHost);

    m_smtpPort = new QSpinBox(page);
    m_smtpPort->setRange(1, 65535);
    m_smtpPort->setValue(m_draft.smtpPort);
    form->addRow(tr("P&ort"), m_smtpPort);
    addErrorLabel(form, core::SettingsField::SmtpPort);

    m_smtpSecurity = new QComboBox(page);
    m_smtpSecurity->addItem(tr("STARTTLS (port 587)"), QStringLiteral("starttls"));
    m_smtpSecurity->addItem(tr("TLS (port 465)"),       QStringLiteral("tls"));
    m_smtpSecurity->addItem(tr("None — local relay only"), QStringLiteral("none"));

    if (const int index = m_smtpSecurity->findData(m_draft.smtpSecurity);
        index >= 0) {
        m_smtpSecurity->setCurrentIndex(index);
    }

    form->addRow(tr("Encr&yption"), m_smtpSecurity);

    // The port and the encryption go together, so changing one offers the other. Not
    // forced: a provider on a non-standard port is unusual but real, and overwriting
    // a deliberate choice would be worse than leaving a mismatch the test button
    // reveals in seconds.
    connect(m_smtpSecurity, &QComboBox::currentIndexChanged, this, [this] {
        const QString security = m_smtpSecurity->currentData().toString();

        if (security == QLatin1String("tls") && m_smtpPort->value() == 587)
            m_smtpPort->setValue(465);
        else if (security == QLatin1String("starttls") && m_smtpPort->value() == 465)
            m_smtpPort->setValue(587);
    });

    m_smtpUsername = new QLineEdit(m_draft.smtpUsername, page);
    m_smtpUsername->setPlaceholderText(tr("you@example.com"));
    form->addRow(tr("&Username"), m_smtpUsername);
    addErrorLabel(form, core::SettingsField::SmtpUsername);

    m_smtpPassword = new QLineEdit(m_draft.smtpPassword, page);
    m_smtpPassword->setEchoMode(QLineEdit::Password);
    form->addRow(tr("Pass&word"), m_smtpPassword);
    addErrorLabel(form, core::SettingsField::SmtpPassword);

    auto* appPassword = new QLabel(
        tr("For Google, Outlook and most other providers this is an <b>app "
           "password</b>, not the password you sign in with. Turn on two-step "
           "verification in your account, then create an app password for "
           "NestDrive. Your ordinary password will be refused."),
        page);
    appPassword->setWordWrap(true);
    appPassword->setStyleSheet(QLatin1String(HintStyle));
    form->addRow(appPassword);

    m_emailSender = new QLineEdit(m_draft.emailSender, page);
    m_emailSender->setPlaceholderText(tr("Leave empty — same as the username"));
    form->addRow(tr("Send &as"), m_emailSender);
    addErrorLabel(form, core::SettingsField::EmailSender);

    // ── Proving it works ──────────────────────────────────────────────────────
    m_sendTestEmail = new QPushButton(tr("Send a &test email"), page);
    form->addRow(QString(), m_sendTestEmail);

    connect(m_sendTestEmail, &QPushButton::clicked, this, [this] {
        // Collected first, so the test uses what is on screen rather than what was
        // last saved. Testing the saved values would make it impossible to try a
        // correction without committing it, which is backwards for the one control
        // whose purpose is finding out whether a correction worked.
        collect();

        m_emailTestResult->setVisible(true);
        m_emailTestResult->setStyleSheet(QLatin1String(HintStyle));
        m_emailTestResult->setText(tr("Sending…"));

        emit testEmailRequested(m_draft);
    });

    m_emailTestResult = new QLabel(page);
    m_emailTestResult->setWordWrap(true);
    m_emailTestResult->setVisible(false);
    form->addRow(m_emailTestResult);

    auto* privacy = new QLabel(
        tr("One thing worth knowing: the link is the way in to your files, so "
           "whoever can read this mailbox can reach your library's sign-in page. "
           "They would still need an account to get past it."),
        page);
    privacy->setWordWrap(true);
    privacy->setStyleSheet(QLatin1String(HintStyle));
    form->addRow(privacy);

    return page;
}

QWidget* SettingsDialog::buildAdvancedPage()
{
    auto* page = new QWidget(this);
    auto* form = new QFormLayout(page);

    auto* warning = new QLabel(
        tr("Nothing here needs changing for an ordinary setup."), page);
    warning->setStyleSheet(QLatin1String(HintStyle));
    warning->setWordWrap(true);
    form->addRow(warning);

    m_tailscaleCertPath = new QLineEdit(m_draft.tailscaleCertPath, page);
    form->addRow(tr("Managed certificate file"), m_tailscaleCertPath);
    addErrorLabel(form, core::SettingsField::TailscaleCertPath);

    m_tailscaleKeyPath = new QLineEdit(m_draft.tailscaleKeyPath, page);
    form->addRow(tr("Managed key file"), m_tailscaleKeyPath);
    addErrorLabel(form, core::SettingsField::TailscaleKeyPath);

    m_managedLocations = new QLabel(page);
    m_managedLocations->setWordWrap(true);
    m_managedLocations->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_managedLocations->setStyleSheet(QLatin1String(HintStyle));
    form->addRow(tr("Written to"), m_managedLocations);

    m_certRenewDays = new QSpinBox(page);
    m_certRenewDays->setRange(1, 89);
    m_certRenewDays->setValue(m_draft.certRenewDays);
    m_certRenewDays->setSuffix(tr(" days before expiry"));
    form->addRow(tr("Renew"), m_certRenewDays);
    addErrorLabel(form, core::SettingsField::CertRenewDays);

    m_configFilePath = new QLabel(page);
    m_configFilePath->setWordWrap(true);
    m_configFilePath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_configFilePath->setStyleSheet(QLatin1String(HintStyle));
    form->addRow(tr("Settings file"), m_configFilePath);

    // ── Diagnostics ──────────────────────────────────────────────────────────
    // Here rather than on a page of its own, because an ordinary setup never needs
    // it — but it needs to be findable without being told where it is, which is why
    // the path is shown rather than merely opened.
    auto* separator = new QFrame(page);
    separator->setFrameShape(QFrame::HLine);
    separator->setFrameShadow(QFrame::Sunken);
    form->addRow(separator);

    m_verboseDiagnostics =
        new QCheckBox(tr("Record every request as well (verbose)"), page);
    m_verboseDiagnostics->setChecked(m_draft.verboseDiagnostics);
    form->addRow(tr("Diagnostics"), m_verboseDiagnostics);

    auto* verboseHint = new QLabel(
        tr("Leave this off unless you are reproducing a problem. With it off the log "
           "records what the server did — starting, stopping, address changes, "
           "certificate and No-IP results — and nothing per request."),
        page);
    verboseHint->setStyleSheet(QLatin1String(HintStyle));
    verboseHint->setWordWrap(true);
    form->addRow(QString(), verboseHint);

    m_logFilePath = new QLabel(page);
    m_logFilePath->setWordWrap(true);
    m_logFilePath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_logFilePath->setStyleSheet(QLatin1String(HintStyle));
    m_logFilePath->setText(core::Logger::instance().filePath().isEmpty()
                               ? tr("No writable location — console output only.")
                               : core::Logger::instance().filePath());
    form->addRow(tr("Log file"), m_logFilePath);

    auto* logButtons = new QHBoxLayout;

    auto* viewLog = new QPushButton(tr("View recent log"), page);
    connect(viewLog, &QPushButton::clicked, this, &SettingsDialog::onViewLog);
    logButtons->addWidget(viewLog);

    auto* openFolder = new QPushButton(tr("Open log folder"), page);
    openFolder->setEnabled(!core::Logger::instance().directory().isEmpty());
    connect(openFolder, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(
            QUrl::fromLocalFile(core::Logger::instance().directory()));
    });
    logButtons->addWidget(openFolder);

    logButtons->addStretch();
    form->addRow(QString(), logButtons);

    return page;
}

void SettingsDialog::onViewLog()
{
    // The last 200 lines rather than the file, which is the difference between a
    // viewer that opens instantly at any size cap and one that loads megabytes into
    // the interface to show the twenty lines anybody actually reads.
    constexpr int LinesShown = 200;

    const QStringList lines = core::Logger::instance().tail(LinesShown);

    QDialog viewer(this);
    viewer.setWindowTitle(tr("Recent log — last %1 lines").arg(LinesShown));
    viewer.resize(900, 560);

    auto* layout = new QVBoxLayout(&viewer);

    auto* text = new QPlainTextEdit(&viewer);
    text->setReadOnly(true);

    // Fixed width, because every line begins with a timestamp and a level tag and the
    // columns only line up in a monospaced face.
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    text->setPlainText(lines.isEmpty()
                           ? tr("Nothing recorded yet.")
                           : lines.join(QLatin1Char('\n')));

    // At the end, which is where the interesting part of a log is.
    text->moveCursor(QTextCursor::End);
    layout->addWidget(text);

    auto* buttons = new QHBoxLayout;

    auto* copy = new QPushButton(tr("Copy to clipboard"), &viewer);
    connect(copy, &QPushButton::clicked, &viewer, [lines] {
        QGuiApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
    });
    buttons->addWidget(copy);
    buttons->addStretch();

    auto* close = new QPushButton(tr("Close"), &viewer);
    close->setDefault(true);
    connect(close, &QPushButton::clicked, &viewer, &QDialog::accept);
    buttons->addWidget(close);

    layout->addLayout(buttons);
    viewer.exec();
}

// ── Live information ─────────────────────────────────────────────────────────

void SettingsDialog::setRemoteStatus(const core::RemoteDiagnosis& diagnosis,
                                     const QString&               url)
{
    m_statusHeadline->setText(diagnosis.headline);
    m_statusHeadline->setStyleSheet(
        diagnosis.blocking
            ? QStringLiteral("font-weight: bold; color: #e08030;")
            : QStringLiteral("font-weight: bold; color: #40b060;"));

    m_statusDetail->setText(diagnosis.detail);

    m_statusWarnings->setVisible(!diagnosis.warnings.isEmpty());
    if (!diagnosis.warnings.isEmpty()) {
        m_statusWarnings->setText(
            tr("Tailscale reports:\n• %1")
                .arg(diagnosis.warnings.join(QStringLiteral("\n• "))));
    }

    m_statusNextStep->setText(diagnosis.nextStep);
    m_statusNextStep->setVisible(!diagnosis.nextStep.isEmpty());

    m_remoteUrl->setText(url);
    m_remoteUrl->setCursorPosition(0);
    m_probeButton->setEnabled(!url.isEmpty());
}

void SettingsDialog::setMethodInUse(const QString& description, const QString& note)
{
    if (note.isEmpty()) {
        m_methodInUse->setVisible(false);
        return;
    }

    // The note first, because it is the part that explains the surprise; the method
    // in use is only useful once it is clear why it is not the one above.
    m_methodInUse->setText(tr("%1 In use: %2.").arg(note, description));
    m_methodInUse->setVisible(true);
}

void SettingsDialog::setTailscaleInfo(const QString& executable,
                                      const QString& versionLine)
{
    if (executable.isEmpty()) {
        // The one state where the instruction has to come before anything else: no
        // amount of correct configuration helps until the program is installed.
        m_tailscaleFound->setText(
            tr("<b>Not found.</b> Install Tailscale from tailscale.com/download and "
               "sign in before starting the server, or give the path above."));
        return;
    }

    m_tailscaleFound->setText(versionLine.isEmpty()
                                  ? executable
                                  : tr("%1 — %2").arg(executable, versionLine));
}

void SettingsDialog::setProbeResult(bool reached, const QString& detail)
{
    m_probeResult->setVisible(true);

    if (!reached) {
        m_probeResult->setStyleSheet(QLatin1String(ErrorStyle));
        m_probeResult->setText(
            tr("Could not connect: %1. Either the server is not running, or it is "
               "listening on a different port.")
                .arg(detail));
        return;
    }

    // Worded to say no more than it has established. A connection made from this
    // machine to its own address never leaves the local network stack, so it passes
    // whether or not the same connection would be dropped arriving from a peer —
    // which is precisely the firewall case people are trying to rule out.
    m_probeResult->setStyleSheet(QLatin1String(HintStyle));
    m_probeResult->setText(
        tr("The server answered on this address, so it is listening on the right "
           "interface and port. That does not prove another device can reach it: "
           "this test is made from this machine, so a firewall blocking incoming "
           "connections would still let it pass. Open the address on the other "
           "device to settle that."));
}

void SettingsDialog::setConfigFilePath(const QString& path)
{
    m_configFilePath->setText(path);
}

void SettingsDialog::setManagedCertificateLocations(const QString& certificate,
                                                    const QString& privateKey)
{
    m_managedLocations->setText(certificate == privateKey
                                    ? certificate
                                    : certificate + QLatin1Char('\n') + privateKey);
}

// ── Saving ───────────────────────────────────────────────────────────────────

void SettingsDialog::refreshEnabledState()
{
    m_tailscalePath->setEnabled(!m_autoDetect->isChecked());
    m_browseTailscale->setEnabled(!m_autoDetect->isChecked());

    // Greyed rather than hidden. A control that disappears leaves the owner unsure
    // whether the setting still exists, and the layout jumping as the method changes
    // is its own small confusion.
    const bool wantsOwnCertificate = m_useHttps->isChecked();
    m_certPath->setEnabled(wantsOwnCertificate);
    m_keyPath->setEnabled(wantsOwnCertificate);
}

void SettingsDialog::collect()
{
    m_draft.nasRoot = m_nasRoot->text().trimmed();
    m_draft.port    = m_port->value();
    m_draft.method  =
        core::RemoteMethod(m_method->currentData().toInt());

    m_draft.autoDetectTailscale = m_autoDetect->isChecked();
    m_draft.tailscalePath       = m_tailscalePath->text().trimmed();
    m_draft.useTailscaleCert    = m_useTailscaleCert->isChecked();
    m_draft.tailscaleCertPath   = m_tailscaleCertPath->text().trimmed();
    m_draft.tailscaleKeyPath    = m_tailscaleKeyPath->text().trimmed();
    m_draft.certRenewDays       = m_certRenewDays->value();

    m_draft.connectionType =
        core::ConnectionType(m_connectionType->currentData().toInt());

    m_draft.ddnsHostname       = m_ddnsHostname->text().trimmed();
    m_draft.ddnsUpdateHostname = m_ddnsUpdateHostname->text().trimmed();
    m_draft.ddnsUsername       = m_ddnsUsername->text().trimmed();

    // Not trimmed. A trailing space is a legal character in a password, and silently
    // removing one would produce an authentication failure nobody could explain.
    m_draft.ddnsPassword = m_ddnsPassword->text();

    m_draft.useHttps        = m_useHttps->isChecked();
    m_draft.certPath        = m_certPath->text().trimmed();
    m_draft.keyPath         = m_keyPath->text().trimmed();
    m_draft.upnpPortForward = m_upnp->isChecked();

    m_draft.verboseDiagnostics = m_verboseDiagnostics->isChecked();

    m_draft.emailNotifications = m_emailEnabled->isChecked();
    m_draft.emailRecipient     = m_emailRecipient->text().trimmed();
    m_draft.smtpHost           = m_smtpHost->text().trimmed();
    m_draft.smtpPort           = m_smtpPort->value();
    m_draft.smtpSecurity       = m_smtpSecurity->currentData().toString();
    m_draft.smtpUsername       = m_smtpUsername->text().trimmed();

    // Not trimmed, for the same reason as the DDNS password above — and more so
    // here: an app password is generated rather than chosen, so the owner has no
    // idea whether it ends in a space and no way to find out.
    m_draft.smtpPassword = m_smtpPassword->text();

    m_draft.emailSender = m_emailSender->text().trimmed();
}

void SettingsDialog::setEmailTestResult(bool ok, const QString& detail)
{
    if (!m_emailTestResult)
        return;

    m_emailTestResult->setVisible(true);

    if (!ok) {
        // The server's own sentence, passed through. It names the real problem —
        // an app password that was never created, a From the account may not use,
        // a host that does not exist — and paraphrasing throws that away.
        m_emailTestResult->setStyleSheet(QLatin1String(ErrorStyle));
        m_emailTestResult->setText(tr("Could not send: %1").arg(detail));
        return;
    }

    m_emailTestResult->setStyleSheet(QLatin1String(HintStyle));
    m_emailTestResult->setText(
        tr("Sent. %1 — if it does not arrive within a minute or two, check the spam "
           "folder.")
            .arg(detail));
}

void SettingsDialog::onSave()
{
    collect();

    const QList<core::SettingsProblem> problems = core::validateSettings(m_draft);
    showProblems(problems);

    if (!problems.isEmpty())
        return;                 // Nothing is written. See the class note.

    accept();
}
